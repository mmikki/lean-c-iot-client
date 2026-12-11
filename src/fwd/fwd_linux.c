/*
 * The forwarding module's Linux part (iotc_fwd_linux.h): the local socket,
 * which the Linux PAL's wait watches, and the local file (FWD-33,
 * api/schemas/fwd-local.schema.json).
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "iotc/iotc_fwd_linux.h"
#include "iotc_pal.h"
#include "iotc_pal_linux.h"

/* --- The local socket (FWD-4) ------------------------------------------------- */

/* "unix:/path", "127.x.y.z:port" or "[::1]:port": no TLS, so nothing that
 * leaves the host. */
static bool broker_address(const char *broker, struct sockaddr_storage *ss, socklen_t *len)
{
    const char *colon;
    char *end = NULL;
    char host[64];
    unsigned long port;

    memset(ss, 0, sizeof(*ss));
    if (strncmp(broker, "unix:/", 6) == 0) {
        struct sockaddr_un *un = (struct sockaddr_un *)ss;
        size_t n = strlen(&broker[5]);

        if (n >= sizeof(un->sun_path)) {
            return false;
        }
        un->sun_family = AF_UNIX;
        memcpy(un->sun_path, &broker[5], n + 1U);
        *len = (socklen_t)sizeof(*un);
        return true;
    }
    colon = strrchr(broker, ':');
    if (colon == NULL || colon == broker || (size_t)(colon - broker) >= sizeof(host) || colon[1] == '\0') {
        return false;
    }
    if (colon[1] < '0' || colon[1] > '9' || strlen(&colon[1]) > 5U) {
        return false;
    }
    port = strtoul(&colon[1], &end, 10);
    if (*end != '\0' || port == 0U || port > 65535U) {
        return false;
    }
    memcpy(host, broker, (size_t)(colon - broker));
    host[colon - broker] = '\0';
    if (strcmp(host, "[::1]") == 0) {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)ss;

        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons((uint16_t)port);
        in6->sin6_addr = in6addr_loopback;
        *len = (socklen_t)sizeof(*in6);
        return true;
    } else {
        struct sockaddr_in *in = (struct sockaddr_in *)ss;

        if (inet_pton(AF_INET, host, &in->sin_addr) != 1 || (ntohl(in->sin_addr.s_addr) >> 24) != 127U) {
            return false;
        }
        in->sin_family = AF_INET;
        in->sin_port = htons((uint16_t)port);
        *len = (socklen_t)sizeof(*in);
        return true;
    }
}

static void sock_close(iotc_fwd_linux_t *l)
{
    if (l->fd >= 0) {
        (void)close(l->fd);
        l->fd = -1;
    }
    iotc_pal_linux_watch(l->pal, -1, 0);
}

static int t_open(void *ctx)
{
    iotc_fwd_linux_t *l = ctx;
    struct sockaddr_storage ss;
    socklen_t len = 0;
    int one = 1;

    sock_close(l);
    if (!broker_address(l->broker, &ss, &len)) {
        return IOTC_PAL_ERROR;
    }
    l->fd = socket(ss.ss_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (l->fd < 0) {
        return IOTC_PAL_ERROR;
    }
    if (ss.ss_family != AF_UNIX) {
        (void)setsockopt(l->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    }
    if (connect(l->fd, (struct sockaddr *)&ss, len) == 0) {
        return 0;
    }
    if (errno == EINPROGRESS) {
        return IOTC_PAL_PENDING;
    }
    sock_close(l);   /* a Unix socket's full backlog too: the forwarder tries again later */
    return IOTC_PAL_ERROR;
}

static int t_connected(void *ctx)
{
    iotc_fwd_linux_t *l = ctx;
    struct pollfd fd = { l->fd, POLLOUT, 0 };
    int error = 0;
    socklen_t len = sizeof(error);

    if (l->fd < 0) {
        return IOTC_PAL_ERROR;
    }
    if (poll(&fd, 1, 0) == 0) {
        return IOTC_PAL_PENDING;
    }
    if (getsockopt(l->fd, SOL_SOCKET, SO_ERROR, &error, &len) != 0 || error != 0) {
        return IOTC_PAL_ERROR;
    }
    return 0;
}

static int sock_error(void)
{
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        return IOTC_PAL_WOULD_BLOCK;
    }
    return errno == EPIPE || errno == ECONNRESET ? IOTC_PAL_CLOSED : IOTC_PAL_ERROR;
}

static int t_send(void *ctx, const uint8_t *buf, size_t len)
{
    const iotc_fwd_linux_t *l = ctx;
    ssize_t n;

    if (l->fd < 0) {
        return IOTC_PAL_ERROR;
    }
    n = send(l->fd, buf, len > INT32_MAX ? INT32_MAX : len, MSG_NOSIGNAL);
    return n >= 0 ? (int)n : sock_error();
}

static int t_recv(void *ctx, uint8_t *buf, size_t len)
{
    const iotc_fwd_linux_t *l = ctx;
    ssize_t n;

    if (l->fd < 0) {
        return IOTC_PAL_ERROR;
    }
    n = recv(l->fd, buf, len > INT32_MAX ? INT32_MAX : len, 0);
    if (n > 0) {
        return (int)n;
    }
    return n == 0 ? IOTC_PAL_CLOSED : sock_error();
}

static void t_close(void *ctx)
{
    sock_close(ctx);
}

static void t_watch(void *ctx, unsigned int want)
{
    const iotc_fwd_linux_t *l = ctx;

    iotc_pal_linux_watch(l->pal, l->fd >= 0 && want != 0U ? l->fd : -1, want);
}

iotc_status_t iotc_fwd_linux_transport(iotc_fwd_linux_t *l, iotc_pal_t *pal, const iotc_fwd_config_t *cfg,
                                       iotc_fwd_transport_t *out)
{
    struct sockaddr_storage ss;
    socklen_t len = 0;

    if (l == NULL || pal == NULL || cfg == NULL || out == NULL || cfg->broker == NULL ||
        !broker_address(cfg->broker, &ss, &len)) {
        return IOTC_E_ARG;
    }
    l->pal = pal;
    l->broker = cfg->broker;
    l->fd = -1;
    memset(out, 0, sizeof(*out));
    out->open = t_open;
    out->connected = t_connected;
    out->send = t_send;
    out->recv = t_recv;
    out->close = t_close;
    out->watch = t_watch;
    out->ctx = l;
    return IOTC_OK;
}

/* --- The local file (FWD-33) ---------------------------------------------------- */

/* The strings the configuration keeps, NUL-terminated, after the file's
 * text in the caller's buffer. */
typedef struct {
    char *buf;
    size_t len;
    size_t used;
} area_t;

static const char *keep(area_t *a, const char *s, size_t n)
{
    char *out;

    if (a->len - a->used < n + 1U) {
        return NULL;
    }
    out = &a->buf[a->used];
    memcpy(out, s, n);
    out[n] = '\0';
    a->used += n + 1U;
    return out;
}

/* Each object's members, as the schema has them: no other, none twice. */
typedef struct {
    const char *const *names;
    uint32_t seen;
} members_t;

static iotc_status_t member(void *ctx, const char *key, size_t key_len, const iotc_json_t *value,
                            iotc_json_type_t type)
{
    members_t *m = ctx;

    (void)value;
    (void)type;
    for (uint32_t i = 0; m->names[i] != NULL; i++) {
        if (strlen(m->names[i]) == key_len && memcmp(m->names[i], key, key_len) == 0) {
            if ((m->seen & (1UL << i)) != 0U) {
                return IOTC_E_FORMAT;
            }
            m->seen |= 1UL << i;
            return IOTC_OK;
        }
    }
    return IOTC_E_FORMAT;
}

static bool only(const iotc_json_t *j, const char *const *names)
{
    members_t m = { names, 0 };

    return iotc_json_each(j, member, &m) == IOTC_OK;
}

/* An object member, or *present false; false if it isn't an object or
 * has a member it shouldn't. */
static bool object(const iotc_json_t *root, const char *path, const char *const *names, iotc_json_t *out,
                   bool *present)
{
    iotc_status_t s = iotc_json_get_obj(root, path, out);

    *present = s == IOTC_OK;
    return (s == IOTC_OK || s == IOTC_E_NOT_FOUND) && (!*present || only(out, names));
}

/* A number within [min, max], or left as it is if absent. */
static bool number(const iotc_json_t *j, const char *path, uint32_t min, uint32_t max, uint32_t *out)
{
    uint32_t v = 0;
    iotc_status_t s = iotc_json_get_u32(j, path, &v);

    if (s == IOTC_E_NOT_FOUND) {
        return true;
    }
    if (s != IOTC_OK || v < min || v > max) {
        return false;
    }
    *out = v;
    return true;
}

/* A string of at most max bytes, kept in the area; left as it is if
 * absent. JSON escapes and control characters are refused, as the reader
 * doesn't decode them. */
static bool string(const iotc_json_t *j, const char *path, size_t max, area_t *a, const char **out)
{
    const char *s = NULL;
    size_t n = 0;
    iotc_status_t st = iotc_json_get_str(j, path, &s, &n);

    if (st == IOTC_E_NOT_FOUND) {
        return true;
    }
    if (st != IOTC_OK || n == 0U || n > max) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\\' || (unsigned char)s[i] < 0x20U) {
            return false;
        }
    }
    *out = keep(a, s, n);
    return *out != NULL;
}

static bool client_id_ok(const char *id)
{
    for (const char *p = id; *p != '\0'; p++) {
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
              strchr("._:-", *p) != NULL)) {
            return false;
        }
    }
    return true;
}

/* The password file's first line, kept in the area: never logged. */
static iotc_status_t read_password(const char *path, area_t *a, const char **out)
{
    FILE *f = fopen(path, "r");
    char *at = &a->buf[a->used];
    size_t room = a->len - a->used;
    size_t n;

    if (f == NULL) {
        return IOTC_E_NOT_FOUND;
    }
    n = room > 1U ? fread(at, 1, room - 1U, f) : 0U;
    if (n == room - 1U && fgetc(f) != EOF) {
        (void)fclose(f);
        return IOTC_E_TOO_LARGE;
    }
    (void)fclose(f);
    for (size_t i = 0; i < n; i++) {
        if (at[i] == '\n' || at[i] == '\r') {
            n = i;
        }
    }
    at[n] = '\0';
    a->used += n + 1U;
    *out = at;
    return IOTC_OK;
}

static const char *const ROOT[] = { "v", "local", "namespaces", "memory", "limits", "diagnostics", "fwd", NULL };
static const char *const LOCAL[] = { "broker", "client_id", "username", "password_file", "keep_alive_s",
                                     "session_expiry_s", NULL };
static const char *const NAMESPACES[] = { "local_up", "local_down", "cloud_up", "cloud_down", NULL };
static const char *const MEMORY[] = { "window", "down_buffer_kib", "max_message_kib", NULL };
static const char *const LIMITS[] = { "max_rules", "publish_per_s", "app_reserved_slots", NULL };
static const char *const DIAGNOSTICS[] = { "stall_report_ms", NULL };

/* No rules: the forwarder forwards nothing until the cloud sends some. */
static const char NO_RULES[] = "{\"rules\":[]}";

static bool read_config(const iotc_json_t *root, area_t *a, iotc_fwd_config_t *cfg, const char **password_file)
{
    iotc_json_t o;
    bool present = false;
    uint32_t v = 0;
    uint32_t n;

    if (!only(root, ROOT) || iotc_json_get_u32(root, "v", &v) != IOTC_OK || v != 1U) {
        return false;
    }
    /* local: the broker is required. */
    if (!object(root, "local", LOCAL, &o, &present) || !present ||
        !string(&o, "broker", 108, a, &cfg->broker) || cfg->broker == NULL ||
        !string(&o, "client_id", 64, a, &cfg->client_id) ||
        (cfg->client_id != NULL && !client_id_ok(cfg->client_id)) ||
        !string(&o, "username", 64, a, &cfg->username) || !string(&o, "password_file", 256, a, password_file)) {
        return false;
    }
    n = cfg->keep_alive_s;
    if (!number(&o, "keep_alive_s", 5, 3600, &n) || !number(&o, "session_expiry_s", 60, UINT32_MAX,
                                                             &cfg->session_expiry_s)) {
        return false;
    }
    cfg->keep_alive_s = (uint16_t)n;
    if (!object(root, "namespaces", NAMESPACES, &o, &present) ||
        (present && (!string(&o, "local_up", 64, a, &cfg->ns.local_up) ||
                     !string(&o, "local_down", 64, a, &cfg->ns.local_down) ||
                     !string(&o, "cloud_up", 64, a, &cfg->ns.cloud_up) ||
                     !string(&o, "cloud_down", 64, a, &cfg->ns.cloud_down)))) {
        return false;
    }
    if (!object(root, "memory", MEMORY, &o, &present)) {
        return false;
    }
    if (present) {
        uint32_t window = 0, down = 0, message = 0;

        if (!number(&o, "window", 1, 64, &window) || !number(&o, "down_buffer_kib", 1, 65536, &down) ||
            !number(&o, "max_message_kib", 1, 256, &message)) {
            return false;
        }
        cfg->window = (uint16_t)window;
        cfg->down_buffer = down * 1024U;
        cfg->max_message = message * 1024U;
    }
    if (!object(root, "limits", LIMITS, &o, &present)) {
        return false;
    }
    if (present) {
        uint32_t rules = 0, rate = 0, reserved = 0;

        if (!number(&o, "max_rules", 1, 64, &rules) || !number(&o, "publish_per_s", 1, 10000, &rate) ||
            !number(&o, "app_reserved_slots", 1, 64, &reserved)) {
            return false;
        }
        cfg->max_rules = (uint16_t)rules;
        cfg->publish_per_s = (uint16_t)rate;
        cfg->app_reserved_slots = (uint16_t)reserved;
    }
    return object(root, "diagnostics", DIAGNOSTICS, &o, &present) &&
           (!present || number(&o, "stall_report_ms", 1, 600000, &cfg->stall_report_ms));
}

iotc_status_t iotc_fwd_linux_load(const char *path, char *buf, size_t len, iotc_fwd_config_t *cfg, iotc_json_t *fwd,
                                  iotc_fwd_why_t *why)
{
    const char *password_file = NULL;
    iotc_fwd_config_t c;
    iotc_json_t root;
    iotc_status_t s;
    area_t a;
    FILE *f;
    size_t n;

    if (path == NULL || buf == NULL || len < 2U || cfg == NULL || fwd == NULL) {
        return IOTC_E_ARG;
    }
    if (why != NULL) {
        *why = IOTC_FWD_WHY_INVALID;
    }
    f = fopen(path, "r");
    if (f == NULL) {
        return IOTC_E_NOT_FOUND;
    }
    n = fread(buf, 1, len - 1U, f);
    if (n == len - 1U && fgetc(f) != EOF) {
        (void)fclose(f);
        return IOTC_E_TOO_LARGE;
    }
    (void)fclose(f);
    buf[n] = '\0';
    a.buf = buf;
    a.len = len;
    a.used = n + 1U;
    memset(&c, 0, sizeof(c));
    if (iotc_json_parse(&root, buf, n) != IOTC_OK || !read_config(&root, &a, &c, &password_file)) {
        return IOTC_E_FORMAT;
    }
    if (password_file != NULL) {
        s = read_password(password_file, &a, &c.password);
        if (s != IOTC_OK) {
            return s;
        }
    }
    s = iotc_json_get_obj(&root, "fwd", fwd);
    if (s == IOTC_E_NOT_FOUND) {
        s = iotc_json_parse(fwd, NO_RULES, sizeof(NO_RULES) - 1U);
    }
    if (s != IOTC_OK) {
        return IOTC_E_FORMAT;
    }
    *cfg = c;
    return IOTC_OK;
}
