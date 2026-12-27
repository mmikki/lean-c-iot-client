/* The example driver's serial port and task: ref_tty.h. */
#include "ref_tty.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "ref_modem.h"

#define TICK_MS 1000            /* the driver's answers have their time limit */
#define LINE_MAX_LEN 128U
#define STOP 'q'
#define RADIO_ON 'r'

static const char *path;
static ref_modem_t driver;
static pthread_t task;
static bool running;
static int asks[2] = { -1, -1 };        /* from the client's loop */

/* The line as far as it has come. One that is too long is dropped whole. */
static char line[LINE_MAX_LEN];
static size_t line_len;

static uint32_t now_s(void)
{
    struct timespec t = { 0, 0 };

    (void)clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)t.tv_sec;
}

static int open_port(void)
{
    const int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    struct termios t;

    if (fd >= 0 && tcgetattr(fd, &t) == 0) {
        cfmakeraw(&t);
        t.c_cflag |= CLOCAL | CREAD;
        (void)cfsetspeed(&t, B115200);
        (void)tcsetattr(fd, TCSANOW, &t);
    }
    line_len = 0;
    return fd;
}

static void take(const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (b[i] != '\r' && b[i] != '\n') {
            if (line_len < sizeof(line)) {
                line[line_len++] = b[i];
            }
            continue;
        }
        if (line_len != 0U && line_len < sizeof(line)) {
            line[line_len] = '\0';
            ref_modem_line(&driver, line);
        }
        line_len = 0;
    }
}

/* false: the port has gone. */
static bool read_port(int fd)
{
    char b[256];

    for (;;) {
        const ssize_t n = read(fd, b, sizeof(b));

        if (n > 0) {
            take(b, (size_t)n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return n < 0 && errno == EAGAIN;
        }
    }
}

/* A command that doesn't go whole has no answer, and the driver goes on. */
static bool write_port(int fd)
{
    const char *command = ref_modem_command(&driver, now_s());
    char b[LINE_MAX_LEN];
    int n;

    if (command == NULL) {
        return true;
    }
    n = snprintf(b, sizeof(b), "%s\r", command);
    return write(fd, b, (size_t)n) >= 0 || errno == EAGAIN || errno == EINTR;
}

static void *run(void *arg)
{
    int fd = -1;

    (void)arg;
    for (;;) {
        struct pollfd p[2] = { { asks[0], POLLIN, 0 }, { -1, POLLIN, 0 } };
        char ask;

        if (fd < 0) {
            fd = open_port();
        }
        if (fd >= 0 && !write_port(fd)) {
            (void)close(fd);
            fd = -1;
            ref_modem_gone(&driver);
        }
        p[1].fd = fd;
        (void)poll(p, 2, TICK_MS);
        while (read(asks[0], &ask, 1) == 1) {
            if (ask == STOP) {
                if (fd >= 0) {
                    (void)close(fd);
                }
                return NULL;
            }
            ref_modem_radio_on(&driver, now_s());
        }
        if (fd >= 0 && p[1].revents != 0 && !read_port(fd)) {
            (void)close(fd);
            fd = -1;
            ref_modem_gone(&driver);
        }
    }
}

bool ref_tty_start(const char *device, iotc_health_modem_t *part)
{
    sigset_t all;
    sigset_t before;

    path = device;
    ref_modem_start(&driver, part, now_s());
    if (pipe2(asks, O_NONBLOCK | O_CLOEXEC) != 0) {
        return false;
    }
    (void)sigfillset(&all);     /* signals end the client's wait, not this task's */
    (void)pthread_sigmask(SIG_SETMASK, &all, &before);
    running = pthread_create(&task, NULL, run, NULL) == 0;
    (void)pthread_sigmask(SIG_SETMASK, &before, NULL);
    return running;
}

static void ask_task(char what)
{
    if (running) {
        while (write(asks[1], &what, 1) < 0 && (errno == EINTR || (errno == EAGAIN && what == STOP))) {
            /* full: it is reading. The end has to reach it, the rest needn't. */
        }
    }
}

void ref_tty_radio_on(void)
{
    ask_task(RADIO_ON);
}

void ref_tty_stop(void)
{
    if (running) {
        ask_task(STOP);
        (void)pthread_join(task, NULL);
        running = false;
        (void)close(asks[0]);
        (void)close(asks[1]);
    }
}
