/*
 * The plain transport: MQTT over the PAL's socket, without TLS. For unit
 * tests only (transport.h): CMake never links it into the client's
 * library. Its handshake is done at once.
 */
#include <string.h>

#include "transport.h"

iotc_status_t iotc_transport_init(NetworkContext_t *n, iotc_pal_t *pal, const iotc_config_t *cfg)
{
    (void)cfg;
    memset(n, 0, sizeof(*n));
    n->pal = pal;
    return IOTC_OK;
}

int iotc_transport_connect(NetworkContext_t *n, const iotc_addr_t *a, uint16_t port)
{
    n->failed = false;
    n->error = 0;
    n->tx_len = 0;
    if (pal_sock_connect(n->pal, a, port) != 0) {
        n->failed = true;
        n->error = IOTC_PAL_ERROR;
        return -1;
    }
    n->open = true;
    return 0;
}

static int fail(NetworkContext_t *n, int error)
{
    n->failed = true;
    n->error = error;
    return -1;
}

int iotc_transport_connect_poll(NetworkContext_t *n)
{
    int r = pal_sock_connect_poll(n->pal);

    if (r == 0 || r == IOTC_PAL_PENDING) {
        return r;
    }
    return fail(n, r);
}

iotc_hs_t iotc_transport_handshake_step(NetworkContext_t *n)
{
    return n->failed ? IOTC_HS_FAILED : IOTC_HS_DONE;
}

uint16_t iotc_transport_plain_tls_version;

uint16_t iotc_transport_tls_version(const NetworkContext_t *n)
{
    (void)n;
    return iotc_transport_plain_tls_version;   /* no TLS: 0, unless a test says */
}

iotc_reason_t iotc_transport_reason(const NetworkContext_t *n)
{
    (void)n;
    return IOTC_REASON_NONE;   /* no TLS to fail */
}

int32_t iotc_transport_recv(NetworkContext_t *n, void *buf, size_t len)
{
    int r;

    if (n->failed) {
        return -1;
    }
    if (len > (size_t)INT32_MAX) {
        len = (size_t)INT32_MAX;
    }
    r = pal_sock_recv(n->pal, buf, len);
    if (r > 0) {
        return r;
    }
    if (r == IOTC_PAL_WOULD_BLOCK) {
        return 0;
    }
    return fail(n, r);   /* closed by the peer, or an error */
}

int iotc_transport_flush(NetworkContext_t *n)
{
    size_t sent = 0;

    if (n->failed) {
        return -1;
    }
    while (sent < n->tx_len) {
        int r = pal_sock_send(n->pal, &n->tx[sent], n->tx_len - sent);
        if (r == IOTC_PAL_WOULD_BLOCK) {
            break;
        }
        if (r <= 0) {
            return fail(n, r == 0 ? IOTC_PAL_ERROR : r);
        }
        sent += (size_t)r;
    }
    memmove(n->tx, &n->tx[sent], n->tx_len - sent);
    n->tx_len -= sent;
    return 0;
}

int32_t iotc_transport_writev(NetworkContext_t *n, TransportOutVector_t *v, size_t count)
{
    size_t total = 0;

    if (n->failed) {
        return -1;
    }
    for (size_t i = 0; i < count; i++) {
        total += v[i].iov_len;
    }
    if (total > sizeof(n->tx) - n->tx_len) {
        /* Make room if the socket takes data now, but never wait for it. */
        if (iotc_transport_flush(n) != 0 || total > sizeof(n->tx) - n->tx_len) {
            return -1;   /* not 0: coreMQTT would call again (transport.h) */
        }
    }
    for (size_t i = 0; i < count; i++) {
        memcpy(&n->tx[n->tx_len], v[i].iov_base, v[i].iov_len);
        n->tx_len += v[i].iov_len;
    }
    return iotc_transport_flush(n) == 0 ? (int32_t)total : -1;
}

size_t iotc_transport_tx_room(const NetworkContext_t *n)
{
    return sizeof(n->tx) - n->tx_len;
}

bool iotc_transport_tx_pending(const NetworkContext_t *n)
{
    return n->tx_len != 0U;
}

bool iotc_transport_rx_pending(const NetworkContext_t *n)
{
    (void)n;
    return false;   /* nothing is held: the socket's readiness tells all */
}

void iotc_transport_shutdown(NetworkContext_t *n)
{
    if (!n->failed) {
        (void)iotc_transport_flush(n);
    }
    iotc_transport_close(n);
}

void iotc_transport_close(NetworkContext_t *n)
{
    if (n->open) {
        pal_sock_close(n->pal);
    }
    n->open = false;
    n->tx_len = 0;
}
