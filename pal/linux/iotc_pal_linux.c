/*
 * The Linux PAL (iotc_pal_linux.h; architecture, section 7). Nothing here
 * blocks but pal_wait()'s poll() (EVT-2).
 */
#include "iotc_pal_linux.h"

#include <dlfcn.h>
#include <errno.h>
#include <p11-kit/pkcs11.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "iotc/iotc_json.h"
#include "iotc_log_json.h"
#include "proxy.h"
#include "resolver.h"
#include "segments.h"

iotc_status_t iotc_pal_linux_init(iotc_pal_t *p, const iotc_pal_linux_config_t *cfg)
{
    memset(p, 0, sizeof(*p));
    p->cfg = *cfg;
    if (p->cfg.log_fd == 0) {
        p->cfg.log_fd = STDERR_FILENO;
    }
    p->sock = -1;
    p->watch_fd = -1;
    if (iotc_pal_proxy_init(p) != IOTC_OK) {
        (void)fprintf(stderr, "iotc_pal_linux: the proxy is not host:port, or its credentials not user:password\n");
        return IOTC_E_ARG;
    }
    p->wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (p->wake_fd < 0 || pthread_mutex_init(&p->lock, NULL) != 0) {
        (void)fprintf(stderr, "iotc_pal_linux: %s\n", strerror(errno));
        return IOTC_E_INTERNAL;
    }
    return iotc_pal_dns_init(p);
}

void iotc_pal_linux_free(iotc_pal_t *p)
{
    pal_sock_close(p);
    iotc_pal_dns_free(p);
    if (p->wake_fd >= 0) {
        (void)close(p->wake_fd);
        p->wake_fd = -1;
    }
    if (p->pkcs11 != NULL) {
        (void)dlclose(p->pkcs11);
        p->pkcs11 = NULL;
    }
    (void)pthread_mutex_destroy(&p->lock);
}

/* --- The socket --------------------------------------------------------------- */

int pal_sock_connect(iotc_pal_t *p, const iotc_addr_t *a, uint16_t port)
{
    struct sockaddr_storage ss;
    socklen_t len;
    int one = 1;

    pal_sock_close(p);
    if (p->proxy.host[0] != '\0') {
        iotc_pal_proxy_connecting(p, port);   /* a tunnel to port, through the proxy (CONN-8) */
        port = p->proxy.port;
    }
    memset(&ss, 0, sizeof(ss));
    if (a->family == 4) {
        struct sockaddr_in *in = (struct sockaddr_in *)&ss;

        in->sin_family = AF_INET;
        in->sin_port = htons(port);
        memcpy(&in->sin_addr, a->addr, 4);
        len = sizeof(*in);
    } else {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&ss;

        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons(port);
        memcpy(&in6->sin6_addr, a->addr, 16);
        len = sizeof(*in6);
    }
    p->sock = socket(ss.ss_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (p->sock < 0) {
        return IOTC_PAL_ERROR;
    }
    /* PoC-1, finding 4: else Nagle's algorithm holds the handshake's last
     * messages back for the server's delayed ACK. */
    (void)setsockopt(p->sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    if (connect(p->sock, (struct sockaddr *)&ss, len) != 0 && errno != EINPROGRESS) {
        pal_sock_close(p);
        return IOTC_PAL_ERROR;
    }
    return 0;
}

int pal_sock_connect_poll(iotc_pal_t *p)
{
    struct pollfd fd = { p->sock, POLLOUT, 0 };
    int error = 0;
    socklen_t len = sizeof(error);

    if (p->sock < 0) {
        return IOTC_PAL_ERROR;
    }
    if (p->proxy.host[0] != '\0' && !iotc_pal_proxy_tcp_phase(p)) {
        return iotc_pal_proxy_connect_poll(p);   /* connected to the proxy: the tunnel */
    }
    if (poll(&fd, 1, 0) == 0) {
        return IOTC_PAL_PENDING;
    }
    if (getsockopt(p->sock, SOL_SOCKET, SO_ERROR, &error, &len) != 0 || error != 0) {
        return IOTC_PAL_ERROR;
    }
    return p->proxy.host[0] != '\0' ? iotc_pal_proxy_connect_poll(p) : 0;
}

static int sock_error(void)
{
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        return IOTC_PAL_WOULD_BLOCK;
    }
    return errno == EPIPE || errno == ECONNRESET ? IOTC_PAL_CLOSED : IOTC_PAL_ERROR;
}

int pal_sock_send(iotc_pal_t *p, const uint8_t *buf, size_t len)
{
    ssize_t n;

    if (p->sock < 0) {
        return IOTC_PAL_ERROR;
    }
    n = send(p->sock, buf, len > INT32_MAX ? INT32_MAX : len, MSG_NOSIGNAL);
    return n >= 0 ? (int)n : sock_error();
}

int pal_sock_recv(iotc_pal_t *p, uint8_t *buf, size_t len)
{
    ssize_t n;

    if (p->sock < 0) {
        return IOTC_PAL_ERROR;
    }
    n = recv(p->sock, buf, len > INT32_MAX ? INT32_MAX : len, 0);
    if (n > 0) {
        return (int)n;
    }
    return n == 0 ? IOTC_PAL_CLOSED : sock_error();
}

void pal_sock_close(iotc_pal_t *p)
{
    if (p->sock >= 0) {
        uint32_t sent = 0;
        uint32_t resent = 0;

        if (iotc_pal_sock_segments(p->sock, &sent, &resent)) {   /* its counts go with it */
            p->segments_known = true;
            p->segments_sent += sent;
            p->segments_resent += resent;
        }
        (void)close(p->sock);   /* Linux sends what is queued, then FIN */
        p->sock = -1;
    }
    iotc_pal_proxy_closed(p);
}

/* --- Time, waiting and waking ------------------------------------------------------ */

uint32_t pal_now_ms(iotc_pal_t *p)
{
    struct timespec ts;

    (void)p;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000U + (uint64_t)ts.tv_nsec / 1000000U);
}

static short poll_events(unsigned int want)
{
    return (short)(((want & IOTC_WAIT_READ) != 0U ? POLLIN : 0) | ((want & IOTC_WAIT_WRITE) != 0U ? POLLOUT : 0));
}

void iotc_pal_linux_watch(iotc_pal_t *p, int fd, unsigned int want)
{
    p->watch_fd = fd;
    p->watch_want = want;
}

void pal_wait(iotc_pal_t *p, uint32_t deadline_ms, unsigned int want)
{
    struct pollfd fds[3 + IOTC_PAL_DNS_FDS];
    nfds_t n = 0;
    unsigned int dns;
    int32_t left = (int32_t)(deadline_ms - pal_now_ms(p));   /* wraps safely */
    uint64_t count;

    fds[n].fd = p->wake_fd;
    fds[n].events = POLLIN;
    n++;
    want = iotc_pal_proxy_want(p, want);   /* the proxy's exchange, while it lasts (CONN-8) */
    if (p->sock >= 0 && want != 0U) {
        fds[n].fd = p->sock;
        fds[n].events = poll_events(want);
        n++;
    }
    if (p->watch_fd >= 0 && p->watch_want != 0U) {
        fds[n].fd = p->watch_fd;
        fds[n].events = poll_events(p->watch_want);
        n++;
    }
    dns = iotc_pal_dns_fds(p, &fds[n]);
    if (poll(fds, n + dns, iotc_pal_dns_timeout(p, left > 0 ? left : 0)) < 0) {
        return;   /* a signal: the loop steps, and the application sees it */
    }
    if (fds[0].revents != 0) {
        (void)read(p->wake_fd, &count, sizeof(count));   /* the count goes back to 0 */
    }
    iotc_pal_dns_process(p, &fds[n], dns);
}

void pal_wake(iotc_pal_t *p)
{
    uint64_t one = 1;

    (void)write(p->wake_fd, &one, sizeof(one));   /* async-signal-safe: a signal handler may call it */
}

void pal_lock(iotc_pal_t *p)
{
    (void)pthread_mutex_lock(&p->lock);
}

void pal_unlock(iotc_pal_t *p)
{
    (void)pthread_mutex_unlock(&p->lock);
}

/* --- The token ---------------------------------------------------------------------- */

iotc_status_t pal_pkcs11(iotc_pal_t *p, const char *module_path, void **functions)
{
    CK_C_GetFunctionList get_list;
    CK_FUNCTION_LIST_PTR list = NULL;

    *functions = NULL;
    if (module_path == NULL) {
        return IOTC_E_NOT_FOUND;
    }
    if (p->pkcs11 != NULL) {
        (void)dlclose(p->pkcs11);   /* iotc_init() again: maybe another library */
    }
    p->pkcs11 = dlopen(module_path, RTLD_NOW | RTLD_LOCAL);
    if (p->pkcs11 == NULL) {
        return IOTC_E_NOT_FOUND;
    }
    /* dlsym() gives an object pointer; POSIX allows the cast. The call is
     * through PKCS#11's own type: calling a function through another is
     * undefined, which the sanitizers refuse. */
    *(void **)(&get_list) = dlsym(p->pkcs11, "C_GetFunctionList");
    if (get_list == NULL || get_list(&list) != CKR_OK) {
        return IOTC_E_NOT_FOUND;
    }
    *functions = list;
    return IOTC_OK;
}

/* --- Randomness and wall-clock time ------------------------------------------------------ */

iotc_status_t pal_random(iotc_pal_t *p, uint8_t *buf, size_t len)
{
    (void)p;
    while (len > 0U) {
        ssize_t n = getrandom(buf, len, 0);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return IOTC_E_INTERNAL;
        }
        buf += n;
        len -= (size_t)n;
    }
    return IOTC_OK;
}

iotc_status_t pal_wall_time(iotc_pal_t *p, int64_t *unix_s)
{
    struct timespec ts;

    (void)p;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        return IOTC_E_NOT_FOUND;
    }
    /* Linux's clock may be wrong after boot; the TLS transport takes a time
     * before the build as none (TLS-8). */
    *unix_s = (int64_t)ts.tv_sec;
    return IOTC_OK;
}

/* --- Logs ------------------------------------------------------------------------------ */

void pal_log(iotc_pal_t *p, const iotc_log_event_t *e)
{
    char line[512];
    size_t len = iotc_log_json(line, sizeof(line) - 1U, e);
    ssize_t n;

    line[len++] = '\n';
    /* One write: lines from two threads don't mix. A signal can end it
     * before it has begun, while the reader is slow. */
    do {
        n = write(p->cfg.log_fd, line, len);
    } while (n < 0 && errno == EINTR);
    if (n != (ssize_t)len) {
        (void)__atomic_fetch_add(&p->log_lost, 1U, __ATOMIC_RELAXED);
    }
}

uint32_t iotc_pal_linux_log_lost(const iotc_pal_t *p)
{
    return __atomic_load_n(&p->log_lost, __ATOMIC_RELAXED);
}

/* --- The device (REG-10) ------------------------------------------------------------------ */

void iotc_pal_linux_set_boot_reason(iotc_pal_t *p, const char *reason)
{
    p->boot_reason = reason;
}

/* The signature is the PAL contract's, which other PALs need writable. */
// cppcheck-suppress constParameterPointer

iotc_status_t pal_device_info(iotc_pal_t *p, iotc_json_writer_t *w)
{
    if (p->cfg.model != NULL) {
        iotc_json_str(w, "model", p->cfg.model);
    }
    if (p->boot_reason != NULL) {
        iotc_json_obj(w, "boot");
        iotc_json_str(w, "reason", p->boot_reason);
        iotc_json_end(w);
    }
    return IOTC_OK;
}

/* Nothing yet: the system's free memory says little about this program,
 * and how worn its flash is only the board's maker can tell. */
// cppcheck-suppress constParameterPointer
iotc_status_t pal_health(iotc_pal_t *p, iotc_json_writer_t *w)
{
    (void)p;
    (void)w;
    return IOTC_OK;
}

iotc_status_t pal_segments(iotc_pal_t *p, uint32_t *sent, uint32_t *resent)
{
    uint32_t sent_now = 0;
    uint32_t resent_now = 0;

    if (iotc_pal_sock_segments(p->sock, &sent_now, &resent_now)) {
        p->segments_known = true;
    }
    *sent = p->segments_sent + sent_now;
    *resent = p->segments_resent + resent_now;
    return p->segments_known ? IOTC_OK : IOTC_E_NOT_FOUND;
}
