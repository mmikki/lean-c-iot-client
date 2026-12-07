#include "transport.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

void transport_init(NetworkContext_t *n, size_t recv_chunk)
{
    memset(n, 0, sizeof(*n));
    n->fd = -1;
    n->recv_chunk = recv_chunk;
}

int transport_connect(NetworkContext_t *n, const char *host, uint16_t port)
{
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(port) };
    int one = 1;

    /* Name resolution is the spike's (D-13): the PoC takes an address. */
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        return -1;
    }
    n->fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (n->fd < 0) {
        return -1;
    }
    n->failed = false;
    n->tx_len = 0;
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

int transport_flush(NetworkContext_t *n)
{
    while (n->tx_len > 0 && !n->failed) {
        ssize_t sent = send(n->fd, n->tx, n->tx_len, MSG_NOSIGNAL);
        if (sent > 0) {
            n->tx_len -= (size_t) sent;
            memmove(n->tx, &n->tx[sent], n->tx_len);
        } else if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            break;
        } else if (sent < 0 && errno == EINTR) {
            continue;
        } else {
            n->failed = true;
        }
    }
    return n->failed ? -1 : 0;
}

bool transport_tx_pending(const NetworkContext_t *n)
{
    return n->tx_len > 0;
}

size_t transport_tx_room(const NetworkContext_t *n)
{
    return POC_TX_QUEUE_SIZE - n->tx_len;
}

void transport_close(NetworkContext_t *n)
{
    if (n->fd >= 0) {
        close(n->fd);
    }
    n->fd = -1;
    n->tx_len = 0;
}

int32_t transport_recv(NetworkContext_t *n, void *buffer, size_t len)
{
    ssize_t got;

    if (n->replay != NULL) {
        return transport_replay_recv(n->replay, buffer, len);
    }
    if (n->failed) {
        return -1;
    }
    if (n->recv_chunk > 0 && len > n->recv_chunk) {
        len = n->recv_chunk;
    }
    got = recv(n->fd, buffer, len, 0);
    if (got > 0) {
        n->rx_bytes += (uint64_t) got;
        return (int32_t) got;
    }
    if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
        return 0;
    }
    n->failed = true;   /* closed by the peer, or an error */
    return -1;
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
    if (POC_TX_QUEUE_SIZE - n->tx_len < total) {
        /* Try to make room, but never wait for it. */
        if (transport_flush(n) != 0) {
            return -1;
        }
        if (POC_TX_QUEUE_SIZE - n->tx_len < total) {
            /* Not 0: coreMQTT would call again until MQTT_SEND_TIMEOUT_MS.
             * The client checks for room first (transport_tx_room), so
             * this is a send failure. */
            return -1;
        }
    }
    for (size_t i = 0; i < count; i++) {
        memcpy(&n->tx[n->tx_len], vectors[i].iov_base, vectors[i].iov_len);
        n->tx_len += vectors[i].iov_len;
    }
    /* Most packets leave at once; the rest wait for the socket to be writable. */
    return transport_flush(n) == 0 ? (int32_t) total : -1;
}

int32_t transport_send(NetworkContext_t *n, const void *buffer, size_t len)
{
    TransportOutVector_t v = { .iov_base = buffer, .iov_len = len };
    return transport_writev(n, &v, 1);
}
