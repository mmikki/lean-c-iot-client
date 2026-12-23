/* systemd's notifications: ref_notify.h. */
#include "ref_notify.h"

#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int fd = -1;
static struct sockaddr_un to;
static socklen_t to_len;

static void notify(const char *state)
{
    if (fd >= 0) {
        /* Not waited for, and a failure is left alone: if it lasts, systemd
         * restarts the service, which is what a silent one needs. */
        (void)sendto(fd, state, strlen(state), MSG_NOSIGNAL | MSG_DONTWAIT, (const struct sockaddr *)&to, to_len);
    }
}

/* name's value, a decimal number; 0 without one. */
static unsigned long long number(const char *name)
{
    const char *s = getenv(name);
    char *end = NULL;
    unsigned long long v;

    if (s == NULL || *s < '0' || *s > '9') {
        return 0;
    }
    errno = 0;
    v = strtoull(s, &end, 10);
    return errno == 0 && *end == '\0' ? v : 0U;
}

uint32_t ref_notify_open(void)
{
    const char *path = getenv("NOTIFY_SOCKET");
    unsigned long long limit_us = number("WATCHDOG_USEC");
    unsigned long long pid = number("WATCHDOG_PID");
    unsigned long long ms;
    size_t len = path != NULL ? strlen(path) : 0U;

    if (len < 2U || len >= sizeof(to.sun_path) || (path[0] != '/' && path[0] != '@')) {
        return 0;
    }
    to.sun_family = AF_UNIX;
    memcpy(to.sun_path, path, len);
    if (path[0] == '@') {
        to.sun_path[0] = '\0';   /* Linux's abstract sockets */
    }
    to_len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len);
    fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || limit_us == 0U || (pid != 0U && pid != (unsigned long long)getpid())) {
        return 0;
    }
    ms = limit_us / 3000U;
    return ms == 0U ? 1U : ms > 3600000U ? 3600000U : (uint32_t)ms;
}

void ref_notify_ready(void)
{
    notify("READY=1");
}

void ref_notify_feed(void)
{
    notify("WATCHDOG=1");
}
