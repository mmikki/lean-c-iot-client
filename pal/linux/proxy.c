/*
 * The Linux PAL's HTTP CONNECT proxy (CONN-8; iotc_pal_linux.h). Hidden
 * from the core: pal_resolve_start() resolves the proxy, pal_sock_connect()
 * connects to it, and pal_sock_connect_poll() reports the connection only
 * once the proxy has opened the tunnel:
 *
 *     CONNECT broker.example:8883 HTTP/1.1
 *     Host: broker.example:8883
 *     Proxy-Authorization: Basic dXNlcjpwYXNz       (with proxy_auth)
 *
 *     HTTP/1.1 200 Connection established
 *
 * Nothing blocks (EVT-2): the request goes out and the reply comes in over
 * as many steps as they take, and pal_wait() waits for what the tunnel
 * needs next, whatever the core asks. The core's TCP timeout covers the
 * whole exchange. The proxy's answer is logged as `proxy.reply`; its
 * credentials never are (LOG-4).
 */
#include <stdlib.h>
#include <string.h>

#include "iotc_pal_linux.h"
#include "proxy.h"

enum {
    PHASE_NONE,     /* no proxy, or the tunnel is open */
    PHASE_TCP,      /* connecting to the proxy */
    PHASE_SEND,     /* sending the request */
    PHASE_REPLY     /* reading the reply's header */
};

/* "host:port" or "[v6]:port" into the PAL's proxy. */
static bool parse_address(iotc_pal_t *p, const char *s)
{
    const char *colon;
    const char *host = s;
    size_t host_len;
    char *end;
    unsigned long port;

    if (s[0] == '[') {
        const char *close = strchr(s, ']');

        if (close == NULL || close[1] != ':') {
            return false;
        }
        host = s + 1;
        host_len = (size_t)(close - host);
        colon = close + 1;
    } else {
        colon = strrchr(s, ':');
        if (colon == NULL || memchr(s, ':', (size_t)(colon - s)) != NULL) {
            return false;   /* a v6 address needs its brackets */
        }
        host_len = (size_t)(colon - s);
    }
    port = strtoul(colon + 1, &end, 10);
    if (host_len == 0U || host_len >= sizeof(p->proxy.host) || colon[1] == '\0' || *end != '\0' || port == 0UL ||
        port > 65535UL) {
        return false;
    }
    memcpy(p->proxy.host, host, host_len);
    p->proxy.host[host_len] = '\0';
    p->proxy.port = (uint16_t)port;
    return true;
}

iotc_status_t iotc_pal_proxy_init(iotc_pal_t *p)
{
    memset(&p->proxy, 0, sizeof(p->proxy));
    if (p->cfg.proxy == NULL) {
        return p->cfg.proxy_auth == NULL ? IOTC_OK : IOTC_E_ARG;
    }
    if (!parse_address(p, p->cfg.proxy)) {
        return IOTC_E_ARG;
    }
    /* Room for the request with the longest host name and port: base64
     * makes the credentials a third longer. */
    if (p->cfg.proxy_auth != NULL &&
        (strchr(p->cfg.proxy_auth, ':') == NULL || (strlen(p->cfg.proxy_auth) + 2U) / 3U * 4U > 256U)) {
        return IOTC_E_ARG;
    }
    return IOTC_OK;
}

static size_t base64(char *out, const uint8_t *in, size_t len)
{
    static const char ABC[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t n = 0;

    for (size_t i = 0; i < len; i += 3U) {
        uint32_t v = (uint32_t)in[i] << 16;

        v |= i + 1U < len ? (uint32_t)in[i + 1U] << 8 : 0U;
        v |= i + 2U < len ? (uint32_t)in[i + 2U] : 0U;
        out[n++] = ABC[(v >> 18) & 63U];
        out[n++] = ABC[(v >> 12) & 63U];
        out[n++] = '=';
        out[n++] = '=';
        if (i + 1U < len) {
            out[n - 2U] = ABC[(v >> 6) & 63U];
        }
        if (i + 2U < len) {
            out[n - 1U] = ABC[v & 63U];
        }
    }
    return n;
}

static bool append(iotc_pal_t *p, const char *s, size_t len)
{
    if (p->proxy.len + len > sizeof(p->proxy.buf)) {
        return false;
    }
    memcpy(&p->proxy.buf[p->proxy.len], s, len);
    p->proxy.len += len;
    return true;
}

/* "host:port", a v6 address in brackets. */
static bool append_target(iotc_pal_t *p)
{
    char port[8];
    size_t n = 0;
    uint16_t v = p->proxy.target_port;
    bool v6 = strchr(p->proxy.target, ':') != NULL;

    do {
        memmove(&port[1], port, n++);
        port[0] = (char)('0' + v % 10U);
        v = (uint16_t)(v / 10U);
    } while (v != 0U);
    return (!v6 || append(p, "[", 1)) && append(p, p->proxy.target, strlen(p->proxy.target)) &&
           (!v6 || append(p, "]", 1)) && append(p, ":", 1) && append(p, port, n);
}

static bool request(iotc_pal_t *p)
{
    p->proxy.len = 0;
    p->proxy.sent = 0;
    if (p->proxy.target == NULL || !append(p, "CONNECT ", 8) || !append_target(p) ||
        !append(p, " HTTP/1.1\r\nHost: ", 17) || !append_target(p) || !append(p, "\r\n", 2)) {
        return false;
    }
    if (p->cfg.proxy_auth != NULL) {
        char auth[256];
        size_t n = base64(auth, (const uint8_t *)p->cfg.proxy_auth, strlen(p->cfg.proxy_auth));
        bool ok = append(p, "Proxy-Authorization: Basic ", 27) && append(p, auth, n) && append(p, "\r\n", 2);

        memset(auth, 0, sizeof(auth));
        if (!ok) {
            return false;
        }
    }
    return append(p, "\r\n", 2);
}

static void log_reply(iotc_pal_t *p, uint32_t status)
{
    iotc_log_field_t f;
    iotc_log_event_t e;

    memset(&f, 0, sizeof(f));
    f.key = (uint8_t)IOTC_KEY_HTTP_STATUS;
    f.type = IOTC_FIELD_U32;
    f.v.u32 = status;
    e.level = status == 200U ? IOTC_LOG_INFO : IOTC_LOG_WARN;
    e.id = (uint16_t)IOTC_LOG_PROXY_REPLY;
    e.fields = &f;
    e.n_fields = 1;
    pal_log(p, &e);
}

/* The reply's status, once its header is in: 0 if it isn't HTTP. */
static uint32_t status_of(const char *b, size_t len)
{
    uint32_t status = 0;

    if (len < 12U || memcmp(b, "HTTP/1.", 7) != 0 || b[8] != ' ') {
        return 0;
    }
    for (size_t i = 9; i < 12U; i++) {
        if (b[i] < '0' || b[i] > '9') {
            return 0;
        }
        status = status * 10U + (uint32_t)(b[i] - '0');
    }
    return status;
}

static int read_reply(iotc_pal_t *p)
{
    const char *end;
    uint32_t status;

    for (;;) {
        int n = pal_sock_recv(p, (uint8_t *)&p->proxy.buf[p->proxy.len], sizeof(p->proxy.buf) - 1U - p->proxy.len);

        if (n == IOTC_PAL_WOULD_BLOCK) {
            return IOTC_PAL_PENDING;
        }
        if (n < 0) {
            return IOTC_PAL_ERROR;   /* the proxy closed it, or the socket failed */
        }
        p->proxy.len += (size_t)n;
        p->proxy.buf[p->proxy.len] = '\0';
        end = strstr(p->proxy.buf, "\r\n\r\n");
        if (end != NULL) {
            break;
        }
        if (p->proxy.len == sizeof(p->proxy.buf) - 1U) {
            log_reply(p, 0);   /* a header longer than any proxy's */
            return IOTC_PAL_ERROR;
        }
    }
    status = status_of(p->proxy.buf, p->proxy.len);
    log_reply(p, status);
    /* The tunnel carries nothing before the client's ClientHello: bytes
     * after the header aren't a tunnel. */
    if (status != 200U || (size_t)(end + 4 - p->proxy.buf) != p->proxy.len) {
        return IOTC_PAL_ERROR;
    }
    p->proxy.phase = PHASE_NONE;
    return 0;
}

void iotc_pal_proxy_connecting(iotc_pal_t *p, uint16_t target_port)
{
    p->proxy.target_port = target_port;
    p->proxy.phase = PHASE_TCP;
}

int iotc_pal_proxy_connect_poll(iotc_pal_t *p)
{
    if (p->proxy.phase == PHASE_TCP) {
        if (!request(p)) {
            return IOTC_PAL_ERROR;
        }
        p->proxy.phase = PHASE_SEND;
    }
    while (p->proxy.phase == PHASE_SEND) {
        int n = pal_sock_send(p, (const uint8_t *)&p->proxy.buf[p->proxy.sent], p->proxy.len - p->proxy.sent);

        if (n == IOTC_PAL_WOULD_BLOCK) {
            return IOTC_PAL_PENDING;
        }
        if (n < 0) {
            return IOTC_PAL_ERROR;
        }
        p->proxy.sent += (size_t)n;
        if (p->proxy.sent == p->proxy.len) {
            memset(p->proxy.buf, 0, p->proxy.len);   /* the credentials, if any */
            p->proxy.len = 0;
            p->proxy.phase = PHASE_REPLY;
        }
    }
    return p->proxy.phase == PHASE_REPLY ? read_reply(p) : 0;
}

bool iotc_pal_proxy_tcp_phase(const iotc_pal_t *p)
{
    return p->proxy.phase == PHASE_TCP;
}

unsigned int iotc_pal_proxy_want(const iotc_pal_t *p, unsigned int want)
{
    switch (p->proxy.phase) {
    case PHASE_SEND:
        return IOTC_WAIT_WRITE;
    case PHASE_REPLY:
        return IOTC_WAIT_READ;
    default:
        return want;
    }
}

void iotc_pal_proxy_closed(iotc_pal_t *p)
{
    memset(p->proxy.buf, 0, sizeof(p->proxy.buf));
    p->proxy.len = 0;
    p->proxy.phase = PHASE_NONE;
}
