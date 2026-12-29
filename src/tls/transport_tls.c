/*
 * The TLS transport: transport.h on Mbed TLS 4.1 over the PAL's socket
 * (architecture, section 5; from the spike's transport.c). Mbed TLS reads
 * and writes through the PAL without blocking: WANT_READ and WANT_WRITE
 * mean "come back after the next wait".
 *
 * Mbed TLS's state is static: one TLS connection per program, as there is
 * one identity (src/core/identity.h). iotc_init() builds the configuration
 * and the context once; each connection resets the context.
 *
 * Time (TLS-8): certificate dates are checked against the PAL's wall-clock
 * time. Until the PAL has one, or while it is earlier than the firmware's
 * build time, the build time is used as the earliest time it can be: a
 * certificate that expired before the build is refused, and one not valid
 * yet is accepted, as the device can't tell.
 */
#include <string.h>

#include <mbedtls/net_sockets.h>   /* only its error codes: MBEDTLS_NET_C is off */
#include <mbedtls/platform_time.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#include "core.h"   /* the profile */
#include "pool_watch.h"
#include "tls.h"
#include "transport.h"

#ifndef IOTC_BUILD_TIME
#error "IOTC_BUILD_TIME: the build's time in seconds since 1970, which CMake sets"
#endif

static struct {
    bool ready;                 /* conf and ssl are set up */
    mbedtls_ssl_config conf;
    mbedtls_ssl_context ssl;
    mbedtls_x509_crt anchors;   /* parsed in place: the application keeps them */
    const char *const *names;   /* the server's, instead of the host's (TLS-12) */
    size_t n_names;
    const char *alpn[2];
    bool want_write;            /* Mbed TLS waits to write: the loop waits for the socket */
    iotc_pal_t *time_pal;       /* for Mbed TLS's time, which has no context */
    bool time_is_build;         /* the last time given was the build time */
    bool no_memory;             /* the connection failed because the pool ran out */
    bool too_large;             /* ... or because what the server sent doesn't fit the receive buffer */
    bool peer_closed;           /* sending failed, as the server has closed the connection */
    uint8_t rx_header;          /* the arriving record: its header's bytes so far, */
    uint16_t rx_len;            /* its length, the header's last two bytes, */
    uint16_t rx_left;           /* and what of that Mbed TLS hasn't taken yet */
} tls;

/* --- Time (TLS-8) ------------------------------------------------------------ */

static mbedtls_time_t wall_time(mbedtls_time_t *out)
{
    int64_t now = 0;

    tls.time_is_build = tls.time_pal == NULL || pal_wall_time(tls.time_pal, &now) != IOTC_OK ||
                        now < (int64_t)IOTC_BUILD_TIME;
    if (tls.time_is_build) {
        now = (int64_t)IOTC_BUILD_TIME;
    }
    if (out != NULL) {
        *out = (mbedtls_time_t)now;
    }
    return (mbedtls_time_t)now;
}

/* --- The server's names (TLS-12) --------------------------------------------- */

static unsigned char lower(unsigned char c)
{
    return c >= (unsigned char)'A' && c <= (unsigned char)'Z' ? (unsigned char)(c + 32U) : c;
}

static bool same_name(const mbedtls_x509_buf *san, const char *name)
{
    if (san->len != strlen(name)) {
        return false;
    }
    for (size_t i = 0; i < san->len; i++) {
        if (lower(san->p[i]) != lower((unsigned char)name[i])) {
            return false;
        }
    }
    return true;
}

/* Whether the certificate has one of the application's names. A certificate
 * without a subjectAltName has none: its common name doesn't count. */
static bool has_a_name(const mbedtls_x509_crt *crt)
{
    for (const mbedtls_x509_sequence *san = &crt->subject_alt_names; san != NULL; san = san->next) {
        if (((unsigned int)san->buf.tag & MBEDTLS_ASN1_TAG_VALUE_MASK) != (unsigned int)MBEDTLS_X509_SAN_DNS_NAME) {
            continue;
        }
        for (size_t i = 0; i < tls.n_names; i++) {
            if (same_name(&san->buf, tls.names[i])) {
                return true;
            }
        }
    }
    return false;
}

/* Mbed TLS's check of each certificate in the server's chain, the server's
 * own at depth 0. With the build time, "not valid yet" can't be known: the
 * real time may be later. With names of the application's, they decide about
 * the name, both ways, and not the host's; every other fault stays. */
// cppcheck-suppress constParameterCallback ; Mbed TLS's callback type
static int verify(void *ctx, mbedtls_x509_crt *crt, int depth, uint32_t *flags)
{
    (void)ctx;
    if (tls.time_is_build) {
        *flags &= ~(uint32_t)MBEDTLS_X509_BADCERT_FUTURE;
    }
    if (depth == 0 && tls.n_names > 0U) {
        if (has_a_name(crt)) {
            *flags &= ~(uint32_t)MBEDTLS_X509_BADCERT_CN_MISMATCH;
        } else {
            *flags |= (uint32_t)MBEDTLS_X509_BADCERT_CN_MISMATCH;
        }
    }
    return 0;
}

/* --- The socket, as Mbed TLS's I/O callbacks ----------------------------------- */

/* A server that refuses the client says why and closes, maybe while the
 * client still signs or has more to send. Sending then fails with the
 * server's word unread in the socket, so what is to be sent is dropped as if
 * it had gone, and the next read finds that word, or the connection's end
 * (CONN-10). TCP never promises that what it took arrives. */
static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    NetworkContext_t *n = ctx;
    int r = pal_sock_send(n->pal, buf, len);

    if (r == IOTC_PAL_CLOSED) {
        tls.peer_closed = true;
    }
    if (tls.peer_closed) {
        return (int)len;
    }
    if (r > 0) {
        return r;
    }
    if (r == IOTC_PAL_WOULD_BLOCK) {
        return MBEDTLS_ERR_SSL_WANT_WRITE;
    }
    return MBEDTLS_ERR_NET_SEND_FAILED;
}

#define RECORD_HEADER 5U        /* type, version, length */
#define RECORD_OVERHEAD 24U     /* AES-GCM's explicit nonce and tag in TLS 1.2; TLS 1.3 adds less */

/* Where in the server's records Mbed TLS is: their headers are in clear. */
static void follow_records(const unsigned char *p, size_t n)
{
    while (n > 0U) {
        if (tls.rx_left > 0U) {
            size_t take = n < tls.rx_left ? n : tls.rx_left;

            tls.rx_left = (uint16_t)(tls.rx_left - take);
            p += take;
            n -= take;
        } else {
            tls.rx_len = (uint16_t)(((unsigned int)tls.rx_len << 8U) | *p);
            tls.rx_header++;
            if (tls.rx_header == RECORD_HEADER) {
                tls.rx_header = 0;
                tls.rx_left = tls.rx_len;
            }
            p++;
            n--;
        }
    }
}

/* Whether the call that returned `ret` failed because a record, or a
 * handshake message in several, doesn't fit the receive buffer. Mbed TLS has
 * no error of its own for it: it takes the header and refuses to ask for
 * the rest, or, if the record just fitted, refuses its contents. */
static bool too_large(int ret)
{
    if (ret == MBEDTLS_ERR_SSL_BAD_INPUT_DATA) {
        return tls.rx_header == 0U && tls.rx_left > 0U && tls.rx_left == tls.rx_len;
    }
    return ret == MBEDTLS_ERR_SSL_INVALID_RECORD && tls.rx_header == 0U && tls.rx_left == 0U &&
           tls.rx_len > MBEDTLS_SSL_IN_CONTENT_LEN + RECORD_OVERHEAD;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    NetworkContext_t *n = ctx;
    int r = pal_sock_recv(n->pal, buf, len);

    if (r > 0) {
        follow_records(buf, (size_t)r);
        return r;
    }
    if (r == IOTC_PAL_WOULD_BLOCK) {
        /* Nothing more comes from a server that has closed. */
        return tls.peer_closed ? MBEDTLS_ERR_NET_CONN_RESET : MBEDTLS_ERR_SSL_WANT_READ;
    }
    return r == IOTC_PAL_CLOSED ? 0 : MBEDTLS_ERR_NET_RECV_FAILED;   /* 0: the end of the stream */
}

static bool would_block(int ret)
{
    if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
        tls.want_write = true;
        return true;
    }
    /* A TLS 1.3 server may send a ticket, which this client doesn't keep
     * (TLS-10): nothing for the caller, and nothing to wait for but data. */
    return ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET;
}

/* Whether the call that returned `ret` failed because the pool ran out. A
 * certificate with a fault of its own, such as its date or its name, is
 * refused for that, whether or not the pool ran out too. */
static bool no_memory(int ret)
{
    if (!iotc_tls_pool_ran_out()) {
        return false;
    }
    if (ret == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED || ret == MBEDTLS_ERR_SSL_BAD_CERTIFICATE) {
        return mbedtls_ssl_get_verify_result(&tls.ssl) == (uint32_t)MBEDTLS_X509_BADCERT_NOT_TRUSTED;
    }
    return true;
}

static int fail(NetworkContext_t *n, int ret)
{
    n->failed = true;
    n->error = ret;
    n->alert = false;
    tls.no_memory = no_memory(ret);
    tls.too_large = too_large(ret);
    if (ret == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE) {
        int alert = mbedtls_ssl_get_fatal_alert(&tls.ssl);

        if (alert >= 0) {
            n->error = alert;   /* which alert says more than that there was one */
            n->alert = true;
        }
    }
    return -1;
}

/* --- Setup ------------------------------------------------------------------------- */

static void release(void)
{
    if (tls.ready) {
        mbedtls_ssl_free(&tls.ssl);
        mbedtls_ssl_config_free(&tls.conf);
        mbedtls_x509_crt_free(&tls.anchors);
        tls.ready = false;
    }
}

static int setup(const iotc_config_t *cfg)
{
    int ret;

    mbedtls_ssl_config_init(&tls.conf);
    mbedtls_ssl_init(&tls.ssl);
    mbedtls_x509_crt_init(&tls.anchors);
    tls.ready = true;
    if (cfg->trust.anchors == NULL || cfg->trust.n_anchors == 0U) {
        return -1;   /* TLS-4: no connection without them */
    }
    if (cfg->trust.n_names > 0U && cfg->trust.names == NULL) {
        return -1;
    }
    for (size_t i = 0; i < cfg->trust.n_names; i++) {
        if (cfg->trust.names[i] == NULL || cfg->trust.names[i][0] == '\0') {
            return -1;
        }
    }
    tls.names = cfg->trust.names;
    tls.n_names = cfg->trust.n_names;
    for (size_t i = 0; i < cfg->trust.n_anchors; i++) {
        ret = mbedtls_x509_crt_parse_der_nocopy(&tls.anchors, cfg->trust.anchors[i].data, cfg->trust.anchors[i].len);
        if (ret != 0) {
            return ret;
        }
    }
    ret = mbedtls_ssl_config_defaults(&tls.conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                      MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0) {
        return ret;
    }
    mbedtls_ssl_conf_authmode(&tls.conf, MBEDTLS_SSL_VERIFY_REQUIRED);           /* TLS-4 */
    mbedtls_ssl_conf_ca_chain(&tls.conf, &tls.anchors, NULL);                    /* TLS-7 */
    mbedtls_ssl_conf_verify(&tls.conf, verify, NULL);                            /* TLS-8 */
    mbedtls_ssl_conf_min_tls_version(&tls.conf, MBEDTLS_SSL_VERSION_TLS1_2);     /* TLS-2, TLS-3 */
#ifdef IOTC_TLS_SMALL_RECORDS
    /* TLS-9. At most 2 KiB: Mbed TLS asks for no more than its send buffer
     * holds. With TLS 1.2 only: Mbed TLS refuses a TLS 1.3 server's answer
     * to the request (docs/upstream-issues.md, UP-19). */
    mbedtls_ssl_conf_max_tls_version(&tls.conf, MBEDTLS_SSL_VERSION_TLS1_2);
    ret = mbedtls_ssl_conf_max_frag_len(&tls.conf, MBEDTLS_SSL_MAX_FRAG_LEN_2048);
    if (ret != 0) {
        return ret;
    }
#endif
    /* The profile's ALPN, on port 443 only, where the server shares the port
     * with HTTPS (CONN-7). */
    if (cfg->profile->alpn != NULL && cfg->port == 443U) {
        tls.alpn[0] = cfg->profile->alpn;
        tls.alpn[1] = NULL;
        ret = mbedtls_ssl_conf_alpn_protocols(&tls.conf, tls.alpn);
        if (ret != 0) {
            return ret;
        }
    }
    ret = iotc_identity_own_cert(&tls.conf);
    if (ret == 0) {
        ret = mbedtls_ssl_setup(&tls.ssl, &tls.conf);
    }
    if (ret == 0) {
        ret = mbedtls_ssl_set_hostname(&tls.ssl, cfg->host);                     /* TLS-4, TLS-5 */
    }
    return ret;
}

iotc_status_t iotc_transport_init(NetworkContext_t *n, iotc_pal_t *pal, const iotc_config_t *cfg)
{
    memset(n, 0, sizeof(*n));
    n->pal = pal;
    release();
    iotc_tls_release = release;
    tls.time_pal = pal;
    (void)mbedtls_platform_set_time(wall_time);
    if (setup(cfg) != 0) {
        release();
        return IOTC_E_ARG;
    }
    mbedtls_ssl_set_bio(&tls.ssl, n, bio_send, bio_recv, NULL);
    return IOTC_OK;
}

/* --- Connection ------------------------------------------------------------------ */

int iotc_transport_connect(NetworkContext_t *n, const iotc_addr_t *a, uint16_t port)
{
    n->failed = false;
    n->error = 0;
    n->alert = false;
    n->tx_len = 0;
    tls.want_write = false;
    tls.peer_closed = false;
    tls.rx_header = 0;
    tls.rx_left = 0;
    iotc_tls_pool_watch();
    if (!tls.ready) {
        return fail(n, MBEDTLS_ERR_SSL_BAD_CONFIG);
    }
    if (mbedtls_ssl_session_reset(&tls.ssl) != 0 || pal_sock_connect(n->pal, a, port) != 0) {
        return fail(n, IOTC_PAL_ERROR);
    }
    n->open = true;
    return 0;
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
    int ret;

    if (n->failed) {
        return IOTC_HS_FAILED;
    }
    if (mbedtls_ssl_is_handshake_over(&tls.ssl) != 0) {
        return IOTC_HS_DONE;
    }
    tls.want_write = false;
    iotc_tls_pool_watch();
    ret = mbedtls_ssl_handshake_step(&tls.ssl);   /* one state (EVT-4) */
    if (ret == 0) {
        return mbedtls_ssl_is_handshake_over(&tls.ssl) ? IOTC_HS_DONE : IOTC_HS_AGAIN;
    }
    if (would_block(ret)) {
        return IOTC_HS_WAIT;
    }
    (void)fail(n, ret);
    return IOTC_HS_FAILED;
}

bool iotc_transport_alert_refuses(int alert)
{
    switch (alert) {
    case MBEDTLS_SSL_ALERT_MSG_HANDSHAKE_FAILURE:   /* also a missing certificate, with TLS 1.2 */
    case MBEDTLS_SSL_ALERT_MSG_BAD_CERT:
    case MBEDTLS_SSL_ALERT_MSG_UNSUPPORTED_CERT:
    case MBEDTLS_SSL_ALERT_MSG_CERT_REVOKED:
    case MBEDTLS_SSL_ALERT_MSG_CERT_EXPIRED:
    case MBEDTLS_SSL_ALERT_MSG_CERT_UNKNOWN:
    case MBEDTLS_SSL_ALERT_MSG_UNKNOWN_CA:
    case MBEDTLS_SSL_ALERT_MSG_ACCESS_DENIED:
    case MBEDTLS_SSL_ALERT_MSG_CERT_REQUIRED:
        return true;
    default:
        return false;
    }
}

iotc_reason_t iotc_transport_reason(const NetworkContext_t *n)
{
    if (n->alert) {
        return iotc_transport_alert_refuses(n->error) ? IOTC_REASON_TLS_REFUSED : IOTC_REASON_TLS_ALERT;
    }
    switch (n->error) {
    case 0:
    case IOTC_PAL_ERROR:
    case IOTC_PAL_CLOSED:
        return IOTC_REASON_NONE;
    default:
        break;
    }
    if (tls.no_memory) {
        return IOTC_REASON_TLS_MEMORY;
    }
    if (tls.too_large) {
        return IOTC_REASON_TLS_RECORD;
    }
    switch (n->error) {
    case MBEDTLS_ERR_X509_CERT_VERIFY_FAILED:
    case MBEDTLS_ERR_SSL_BAD_CERTIFICATE:   /* not for a TLS server's use, or unreadable */
        return IOTC_REASON_TLS_VERIFY;
    case MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE:   /* which, unknown */
        return IOTC_REASON_TLS_ALERT;
    default:
        return IOTC_REASON_TLS;
    }
}

/* --- Sending: whole packets into the queue, the queue into TLS ------------------- */

int iotc_transport_flush(NetworkContext_t *n)
{
    if (n->failed) {
        return -1;
    }
    if (!mbedtls_ssl_is_handshake_over(&tls.ssl)) {
        return 0;   /* the handshake writes its own messages */
    }
    tls.want_write = false;
    iotc_tls_pool_watch();
    while (n->tx_len > 0U) {
        int ret = mbedtls_ssl_write(&tls.ssl, n->tx, n->tx_len);

        if (ret > 0) {
            n->tx_len -= (size_t)ret;
            memmove(n->tx, &n->tx[ret], n->tx_len);
        } else if (would_block(ret)) {
            break;   /* the same bytes go again next time, as Mbed TLS requires */
        } else {
            return fail(n, ret);
        }
    }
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

uint16_t iotc_transport_tls_version(const NetworkContext_t *n)
{
    if (!n->open || !tls.ready || !mbedtls_ssl_is_handshake_over(&tls.ssl)) {
        return 0;
    }
    return (uint16_t)mbedtls_ssl_get_version_number(&tls.ssl);
}

size_t iotc_transport_tx_room(const NetworkContext_t *n)
{
    return sizeof(n->tx) - n->tx_len;
}

bool iotc_transport_tx_pending(const NetworkContext_t *n)
{
    return n->tx_len != 0U || tls.want_write;
}

/* --- Receiving ---------------------------------------------------------------------- */

int32_t iotc_transport_recv(NetworkContext_t *n, void *buf, size_t len)
{
    int ret;

    if (n->failed) {
        return -1;
    }
    iotc_tls_pool_watch();
    ret = mbedtls_ssl_read(&tls.ssl, buf, len);
    if (ret > 0) {
        return (int32_t)ret;
    }
    if (would_block(ret)) {
        return 0;
    }
    return fail(n, ret == 0 ? MBEDTLS_ERR_SSL_CONN_EOF : ret);   /* closed, close_notify, or an error */
}

bool iotc_transport_rx_pending(const NetworkContext_t *n)
{
    return n->open && !n->failed &&
           (mbedtls_ssl_get_bytes_avail(&tls.ssl) > 0U || mbedtls_ssl_check_pending(&tls.ssl) != 0);
}

/* --- Closing ---------------------------------------------------------------------------- */

void iotc_transport_shutdown(NetworkContext_t *n)
{
    if (n->open && !n->failed && mbedtls_ssl_is_handshake_over(&tls.ssl)) {
        (void)iotc_transport_flush(n);
        (void)mbedtls_ssl_close_notify(&tls.ssl);   /* once: never wait for it */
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
    tls.want_write = false;
}
