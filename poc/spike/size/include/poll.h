/* Code-size build only: see sys/socket.h. */
#ifndef SIZE_POLL_H
#define SIZE_POLL_H

#define POLLIN 0x001
#define POLLOUT 0x004
#define POLLERR 0x008
#define POLLHUP 0x010

struct pollfd {
    int fd;
    short events;
    short revents;
};

#endif
