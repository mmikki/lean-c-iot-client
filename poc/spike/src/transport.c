#include "transport.h"

#include "platform.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <mbedtls/net_sockets.h>   /* only its error codes */

/* --- The socket, as Mbed TLS's I/O callbacks ----------------------------- */

static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    NetworkContext_t *n = ctx;
    ssize_t sent = send(n->fd, buf, len, MSG_NOSIGNAL);

    if (sent >= 0) {
        n->wire_tx += (uint64_t) sent;
        return (int) sent;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        return MBEDTLS_ERR_SSL_WANT_WRITE;
    }
    n->sys_errno = errno;
    return errno == EPIPE || errno == ECONNRESET ? MBEDTLS_ERR_NET_CONN_RESET : MBEDTLS_ERR_NET_SEND_FAILED;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    NetworkContext_t *n = ctx;
    ssize_t got;

    if (n->recv_chunk > 0U && len > n->recv_chunk) {
        len = n->recv_chunk;
    }
    got = recv(n->fd, buf, len, 0);
    if (got > 0) {
        n->wire_rx += (uint64_t) got;
        n->wire_reads++;
        return (int) got;
    }
    if (got == 0) {
        return MBEDTLS_ERR_SSL_CONN_EOF;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        return MBEDTLS_ERR_SSL_WANT_READ;
    }
    n->sys_errno = errno;
    return errno == ECONNRESET ? MBEDTLS_ERR_NET_CONN_RESET : MBEDTLS_ERR_NET_RECV_FAILED;
}

static bool would_block(NetworkContext_t *n, int ret)
{
    if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
        n->want_write = true;
        return true;
    }
    return ret == MBEDTLS_ERR_SSL_WANT_READ;
}

static int fail(NetworkContext_t *n, int ret)
{
    n->failed = true;
    n->tls_error = ret;
    return -1;
}

/* --- Connection ------------------------------------------------------------ */

int transport_init(NetworkContext_t *n, const mbedtls_ssl_config *conf, const char *server_name,
                   size_t recv_chunk)
{
    memset(n, 0, sizeof(*n));
    n->fd = -1;
    n->recv_chunk = recv_chunk;
    mbedtls_ssl_init(&n->ssl);
    if (mbedtls_ssl_setup(&n->ssl, conf) != 0 ||
        mbedtls_ssl_set_hostname(&n->ssl, server_name) != 0) {   /* TLS-4, TLS-5 */
        return -1;
    }
    mbedtls_ssl_set_bio(&n->ssl, n, bio_send, bio_recv, NULL);
    return 0;
}

int transport_connect(NetworkContext_t *n, const struct in_addr *address, uint16_t port)
{
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr = *address };
    int one = 1;

    if (mbedtls_ssl_session_reset(&n->ssl) != 0) {
        return -1;
    }
    n->fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (n->fd < 0) {
        return -1;
    }
    n->failed = false;
    n->want_write = false;
    n->tls_error = 0;
    n->sys_errno = 0;
    n->tx_len = 0;
    n->handshake_steps = 0;
    n->ecc_steps = 0;
    n->ecc_step_max_us = 0;
    n->hs_busy_us = 0;
    n->wire_rx = n->wire_tx = 0;     /* per connection: tls.handshake reports its own */
    n->wire_reads = 0;
    n->hs_max_us = 0;
    n->hs_max_state = -1;
    /* PoC-1, finding 4: without it, Nagle's algorithm holds back the
     * client's last handshake messages for the server's delayed ACK. */
    (void) setsockopt(n->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    if (connect(n->fd, (struct sockaddr *) &addr, sizeof(addr)) != 0 && errno != EINPROGRESS) {
        transport_close(n);
        return -1;
    }
    return 0;
}

int transport_connected(NetworkContext_t *n)
{
    int error = 0;
    socklen_t len = sizeof(error);

    if (getsockopt(n->fd, SOL_SOCKET, SO_ERROR, &error, &len) != 0 || error != 0) {
        return -1;
    }
    return 0;
}

transport_hs_t transport_handshake_step(NetworkContext_t *n)
{
    uint64_t start, took;
    int ret, state;

    if (mbedtls_ssl_is_handshake_over(&n->ssl)) {
        return TRANSPORT_HS_DONE;
    }
    n->want_write = false;
    /* The state is private in Mbed TLS: read here for the measurement only. */
    state = n->ssl.MBEDTLS_PRIVATE(state);
    start = poc_now_us();
    ret = mbedtls_ssl_handshake_step(&n->ssl);
    took = poc_now_us() - start;
    n->hs_busy_us += took;
    if (took > n->hs_max_us) {
        n->hs_max_us = (uint32_t) took;
        n->hs_max_state = state;
    }
    if (ret == 0) {
        n->handshake_steps++;
        return mbedtls_ssl_is_handshake_over(&n->ssl) ? TRANSPORT_HS_DONE : TRANSPORT_HS_AGAIN;
    }
    if (ret == MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS) {
        /* Restartable ECC (identity.c): the state's ECC work stopped at its
         * limit, and goes on at the next call. Nothing to wait for. */
        n->handshake_steps++;
        n->ecc_steps++;
        if (took > n->ecc_step_max_us) {
            n->ecc_step_max_us = (uint32_t) took;
        }
        return TRANSPORT_HS_AGAIN;
    }
    if (would_block(n, ret)) {
        return TRANSPORT_HS_WAIT;
    }
    (void) fail(n, ret);
    return TRANSPORT_HS_FAILED;
}

uint32_t transport_verify_result(const NetworkContext_t *n)
{
    return mbedtls_ssl_get_verify_result(&n->ssl);
}

/* --- Sending: whole packets into the queue, the queue into TLS ------------ */

int transport_flush(NetworkContext_t *n)
{
    if (n->failed) {
        return -1;
    }
    if (!mbedtls_ssl_is_handshake_over(&n->ssl)) {
        return 0;   /* the handshake writes its own messages */
    }
    n->want_write = false;
    while (n->tx_len > 0U) {
        int ret = mbedtls_ssl_write(&n->ssl, n->tx, n->tx_len);
        if (ret > 0) {
            n->tx_len -= (size_t) ret;
            memmove(n->tx, &n->tx[ret], n->tx_len);
        } else if (would_block(n, ret)) {
            /* The same bytes go again next time, as Mbed TLS requires. */
            break;
        } else {
            return fail(n, ret);
        }
    }
    return 0;
}

bool transport_tx_pending(const NetworkContext_t *n)
{
    return n->tx_len > 0U || n->want_write;
}

size_t transport_tx_room(const NetworkContext_t *n)
{
    return SPIKE_TX_QUEUE_SIZE - n->tx_len;
}

int32_t transport_writev(NetworkContext_t *n, TransportOutVector_t *vectors, size_t count)
{
    size_t total = 0;

    for (size_t i = 0; i < count; i++) {
        total += vectors[i].iov_len;
    }
    if (n->replay != NULL && n->replay->tx_discard > 0U) {
        return transport_replay_writev(n->replay, total);
    }
    if (n->failed) {
        return -1;
    }
    if (SPIKE_TX_QUEUE_SIZE - n->tx_len < total) {
        /* Try to make room, but never wait for it. */
        if (transport_flush(n) != 0) {
            return -1;
        }
        if (SPIKE_TX_QUEUE_SIZE - n->tx_len < total) {
            /* Not 0: coreMQTT would call again until MQTT_SEND_TIMEOUT_MS.
             * The client checks for room first, so this is a send failure. */
            return -1;
        }
    }
    for (size_t i = 0; i < count; i++) {
        memcpy(&n->tx[n->tx_len], vectors[i].iov_base, vectors[i].iov_len);
        n->tx_len += vectors[i].iov_len;
    }
    return transport_flush(n) == 0 ? (int32_t) total : -1;
}

int32_t transport_send(NetworkContext_t *n, const void *buffer, size_t len)
{
    TransportOutVector_t v = { .iov_base = buffer, .iov_len = len };
    return transport_writev(n, &v, 1);
}

/* --- Receiving ------------------------------------------------------------- */

int32_t transport_recv(NetworkContext_t *n, void *buffer, size_t len)
{
    int ret;

    if (n->replay != NULL) {
        return transport_replay_recv(n->replay, buffer, len);
    }
    if (n->failed) {
        return -1;
    }
    ret = mbedtls_ssl_read(&n->ssl, buffer, len);
    if (ret > 0) {
        n->rx_bytes += (uint64_t) ret;
        return (int32_t) ret;
    }
    if (ret == 0) {
        ret = MBEDTLS_ERR_SSL_CONN_EOF;
    }
    if (would_block(n, ret)) {
        return 0;
    }
    return fail(n, ret);   /* closed by the peer, close_notify, or an error */
}

bool transport_rx_pending(const NetworkContext_t *n)
{
    return n->fd >= 0 && !n->failed &&
           (mbedtls_ssl_get_bytes_avail(&n->ssl) > 0U || mbedtls_ssl_check_pending(&n->ssl) != 0);
}

void transport_shutdown(NetworkContext_t *n)
{
    if (n->fd >= 0 && !n->failed && mbedtls_ssl_is_handshake_over(&n->ssl)) {
        (void) mbedtls_ssl_close_notify(&n->ssl);   /* once: never wait for it */
    }
    transport_close(n);
}

void transport_close(NetworkContext_t *n)
{
    if (n->fd >= 0) {
        close(n->fd);
    }
    n->fd = -1;
    n->tx_len = 0;
    n->want_write = false;
}
