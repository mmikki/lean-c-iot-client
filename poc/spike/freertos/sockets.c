/*
 * Spike on FreeRTOS: the POSIX socket calls the portable code makes
 * (src/transport.c, src/client.c), and poll(), on FreeRTOS-Plus-TCP. The
 * declarations are size/include's.
 *
 * Every socket is non-blocking (zero send and receive timeouts), and poll()
 * is FreeRTOS_select() on one socket set. Where Plus-TCP differs from POSIX:
 * - A connecting socket counts as writable in FreeRTOS_select() before it
 *   is connected (it has room to send). So poll() doesn't ask Plus-TCP for
 *   "writable" while connecting: it checks FreeRTOS_issocketconnected(),
 *   waking every CONNECT_POLL_MS to look.
 * - There is no SO_ERROR: getsockopt() answers from the connection state.
 * - FreeRTOS_closesocket() drops what is still unsent. close() therefore
 *   calls FreeRTOS_shutdown(), which sends FIN once the data is out, and
 *   the socket is released later, when the connection has closed or after
 *   CLOSE_LINGER_MS (Plus-TCP's documented way to close).
 * - TCP_NODELAY: Plus-TCP has no Nagle algorithm to turn off.
 */
#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>

#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_IP.h"
#include "FreeRTOS_Sockets.h"

/* FreeRTOS_Sockets.h makes socklen_t a macro for uint32_t; the POSIX
 * prototypes above were declared with sys/socket.h's type. */
#undef socklen_t

#include "fw.h"

#define FD_BASE 3             /* after stdin, stdout and stderr */
#define MAX_SOCKETS 2         /* the connection, and one closing */
#define CONNECT_POLL_MS 5U
#define CLOSE_LINGER_MS 2000U

typedef enum { SLOT_FREE, SLOT_OPEN, SLOT_CLOSING } slot_state_t;

static struct {
    slot_state_t state;
    Socket_t s;
    bool connecting;
    TickType_t closed_at;
} slots[MAX_SOCKETS];

static SocketSet_t set;

static int slot_of(int fd)
{
    int i = fd - FD_BASE;
    return i >= 0 && i < MAX_SOCKETS && slots[i].state == SLOT_OPEN ? i : -1;
}

/* Release the closing sockets whose connection has ended. */
static void reap(bool force)
{
    for (int i = 0; i < MAX_SOCKETS; i++) {
        uint8_t byte;
        if (slots[i].state != SLOT_CLOSING) {
            continue;
        }
        /* Drain what the peer still sends: recv fails once it has closed. */
        while (FreeRTOS_recv(slots[i].s, &byte, 1, 0) > 0) {
        }
        if (force || FreeRTOS_recv(slots[i].s, &byte, 1, 0) < 0
            || xTaskGetTickCount() - slots[i].closed_at > pdMS_TO_TICKS(CLOSE_LINGER_MS)) {
            FreeRTOS_closesocket(slots[i].s);
            slots[i].state = SLOT_FREE;
        }
    }
}

bool sockets_closing(void)
{
    reap(false);
    for (int i = 0; i < MAX_SOCKETS; i++) {
        if (slots[i].state == SLOT_CLOSING) {
            return true;
        }
    }
    return false;
}

int socket(int domain, int type, int protocol)
{
    static const TickType_t zero = 0;
    int i;

    (void) protocol;
    if (domain != AF_INET || (type & 0xff) != SOCK_STREAM) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    reap(false);
    for (i = 0; i < MAX_SOCKETS && slots[i].state != SLOT_FREE; i++) {
    }
    if (i == MAX_SOCKETS) {
        errno = EMFILE;
        return -1;
    }
    if (set == NULL && (set = FreeRTOS_CreateSocketSet()) == NULL) {
        errno = ENOMEM;
        return -1;
    }
    slots[i].s = FreeRTOS_socket(FREERTOS_AF_INET, FREERTOS_SOCK_STREAM, FREERTOS_IPPROTO_TCP);
    if (slots[i].s == FREERTOS_INVALID_SOCKET) {
        errno = ENOBUFS;
        return -1;
    }
    FreeRTOS_setsockopt(slots[i].s, 0, FREERTOS_SO_RCVTIMEO, &zero, sizeof(zero));
    FreeRTOS_setsockopt(slots[i].s, 0, FREERTOS_SO_SNDTIMEO, &zero, sizeof(zero));
    slots[i].state = SLOT_OPEN;
    slots[i].connecting = false;
    return FD_BASE + i;
}

int connect(int fd, const struct sockaddr *addr, socklen_t len)
{
    const struct sockaddr_in *in = (const struct sockaddr_in *) addr;
    struct freertos_sockaddr to;
    int i = slot_of(fd);
    BaseType_t ret;

    if (i < 0 || len < sizeof(*in) || in->sin_family != AF_INET) {
        errno = i < 0 ? EBADF : EINVAL;
        return -1;
    }
    memset(&to, 0, sizeof(to));
    to.sin_len = sizeof(to);
    to.sin_family = FREERTOS_AF_INET;
    to.sin_port = in->sin_port;                       /* both in network order */
    to.sin_address.ulIP_IPv4 = in->sin_addr.s_addr;
    ret = FreeRTOS_connect(slots[i].s, &to, sizeof(to));
    if (ret == 0) {
        return 0;
    }
    if (ret == -pdFREERTOS_ERRNO_EWOULDBLOCK) {       /* started: non-blocking */
        slots[i].connecting = true;
        errno = EINPROGRESS;
        return -1;
    }
    errno = ECONNREFUSED;
    return -1;
}

int getsockopt(int fd, int level, int name, void *value, socklen_t *len)
{
    int i = slot_of(fd), error;

    if (i < 0 || level != SOL_SOCKET || name != SO_ERROR || *len < sizeof(int)) {
        errno = i < 0 ? EBADF : ENOPROTOOPT;
        return -1;
    }
    error = FreeRTOS_issocketconnected(slots[i].s) > 0 ? 0 : ECONNREFUSED;
    memcpy(value, &error, sizeof(error));
    *len = sizeof(error);
    return 0;
}

int setsockopt(int fd, int level, int name, const void *value, socklen_t len)
{
    (void) value;
    (void) len;
    if (slot_of(fd) < 0) {
        errno = EBADF;
        return -1;
    }
    if (level == IPPROTO_TCP && name == TCP_NODELAY) {
        return 0;
    }
    errno = ENOPROTOOPT;
    return -1;
}

ssize_t send(int fd, const void *buf, size_t len, int flags)
{
    int i = slot_of(fd);
    BaseType_t ret;

    (void) flags;   /* MSG_NOSIGNAL: there are no signals */
    if (i < 0) {
        errno = EBADF;
        return -1;
    }
    ret = FreeRTOS_send(slots[i].s, buf, len, 0);
    if (ret > 0) {
        return ret;
    }
    if (ret == 0 || ret == -pdFREERTOS_ERRNO_ENOSPC || ret == -pdFREERTOS_ERRNO_EWOULDBLOCK) {
        errno = EAGAIN;
    } else if (ret == -pdFREERTOS_ERRNO_ENOTCONN) {
        errno = EPIPE;
    } else {
        errno = ret == -pdFREERTOS_ERRNO_ENOMEM ? ENOMEM : EIO;
    }
    return -1;
}

ssize_t recv(int fd, void *buf, size_t len, int flags)
{
    int i = slot_of(fd);
    BaseType_t ret;

    (void) flags;
    if (i < 0) {
        errno = EBADF;
        return -1;
    }
    ret = FreeRTOS_recv(slots[i].s, buf, len, 0);
    if (ret > 0) {
        return ret;
    }
    if (ret == 0 || ret == -pdFREERTOS_ERRNO_EWOULDBLOCK) {
        errno = EAGAIN;
        return -1;
    }
    if (ret == -pdFREERTOS_ERRNO_ENOTCONN) {
        return 0;   /* closed: Plus-TCP says the same for a FIN and a reset */
    }
    errno = ret == -pdFREERTOS_ERRNO_ENOMEM ? ENOMEM : EIO;
    return -1;
}

int close(int fd)
{
    int i = slot_of(fd);

    if (i < 0) {
        errno = EBADF;
        return -1;
    }
    FreeRTOS_FD_CLR(slots[i].s, set, eSELECT_ALL);
    if (FreeRTOS_shutdown(slots[i].s, FREERTOS_SHUT_RDWR) == 0) {
        slots[i].state = SLOT_CLOSING;
        slots[i].closed_at = xTaskGetTickCount();
    } else {
        FreeRTOS_closesocket(slots[i].s);   /* never connected: nothing to send */
        slots[i].state = SLOT_FREE;
    }
    return 0;
}

/* What happened on fds, from the bits the last FreeRTOS_select() found.
 * Returns how many have events. */
static int collect(struct pollfd *fds, nfds_t nfds, bool *connecting)
{
    int ready = 0;

    *connecting = false;
    for (nfds_t n = 0; n < nfds; n++) {
        int i = slot_of(fds[n].fd);
        EventBits_t bits;

        if (fds[n].fd < 0) {
            continue;
        }
        if (i < 0) {
            fds[n].revents = POLLNVAL;
            ready++;
            continue;
        }
        bits = FreeRTOS_FD_ISSET(slots[i].s, set);
        fds[n].revents = 0;
        if (slots[i].connecting) {
            BaseType_t c = FreeRTOS_issocketconnected(slots[i].s);
            if (c > 0) {
                slots[i].connecting = false;
                fds[n].revents |= (short) (fds[n].events & POLLOUT);
            } else if ((bits & eSELECT_EXCEPT) != 0U || c < 0) {
                fds[n].revents |= POLLERR;
            } else {
                *connecting = true;
            }
        } else {
            if ((bits & eSELECT_READ) != 0U) {
                fds[n].revents |= (short) (fds[n].events & POLLIN);
            }
            if ((bits & eSELECT_WRITE) != 0U) {
                fds[n].revents |= (short) (fds[n].events & POLLOUT);
            }
            if ((bits & eSELECT_EXCEPT) != 0U) {
                fds[n].revents |= POLLHUP | (short) (fds[n].events & POLLIN);   /* read: EOF */
            }
        }
        if (fds[n].revents != 0) {
            ready++;
        }
    }
    return ready;
}

int poll(struct pollfd *fds, nfds_t nfds, int timeout_ms)
{
    TickType_t start = xTaskGetTickCount();
    TickType_t limit = timeout_ms < 0 ? portMAX_DELAY : pdMS_TO_TICKS((uint32_t) timeout_ms);
    bool connecting = false;
    int ready;

    reap(false);
    for (int i = 0; i < MAX_SOCKETS; i++) {
        if (slots[i].state == SLOT_OPEN) {
            FreeRTOS_FD_CLR(slots[i].s, set, eSELECT_ALL);
        }
    }
    for (nfds_t n = 0; n < nfds; n++) {
        int i = slot_of(fds[n].fd);
        EventBits_t bits = eSELECT_EXCEPT;

        fds[n].revents = 0;
        if (i < 0) {
            continue;
        }
        if ((fds[n].events & POLLIN) != 0) {
            bits |= eSELECT_READ;
        }
        if ((fds[n].events & POLLOUT) != 0 && !slots[i].connecting) {
            bits |= eSELECT_WRITE;
        }
        connecting = connecting || slots[i].connecting;
        FreeRTOS_FD_SET(slots[i].s, set, bits);
    }
    if (set == NULL) {   /* no socket yet: only the timeout */
        vTaskDelay(limit);
        return 0;
    }
    for (;;) {
        TickType_t waited = xTaskGetTickCount() - start;
        TickType_t wait = waited < limit ? limit - waited : 0;

        if (connecting && wait > pdMS_TO_TICKS(CONNECT_POLL_MS)) {
            wait = pdMS_TO_TICKS(CONNECT_POLL_MS);
        }
        (void) FreeRTOS_select(set, wait);
        ready = collect(fds, nfds, &connecting);
        if (ready > 0 || xTaskGetTickCount() - start >= limit) {
            return ready;
        }
    }
}

/* --- Addresses ------------------------------------------------------------ */

int inet_pton(int af, const char *src, void *dst)
{
    if (af != AF_INET) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    return FreeRTOS_inet_pton4(src, dst) == pdPASS ? 1 : 0;
}

const char *inet_ntop(int af, const void *src, char *dst, socklen_t size)
{
    if (af != AF_INET) {
        errno = EAFNOSUPPORT;
        return NULL;
    }
    return FreeRTOS_inet_ntop4(src, dst, size);
}
