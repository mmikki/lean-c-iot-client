/* What scripts/misra/check.py tells cppcheck of the system's headers, which
 * it doesn't read: names, so that it can follow the expressions they are in.
 * Never compiled. */
#include <stdint.h>

#define AF_INET 2
#define AF_INET6 10
#define AF_UNIX 1
#define CLOCK_REALTIME 0
#define EAGAIN 11
#define EINPROGRESS 115
#define EINTR 4
#define EWOULDBLOCK 11
#define IPPROTO_TCP 6
#define POLLERR 8
#define POLLHUP 16
#define POLLIN 1
#define POLLOUT 4
#define SOL_SOCKET 1
#define SO_ERROR 4
#define TCP_INFO 11
#define ARES_SUCCESS 0
#define ARES_EDESTRUCTION 16
#define ARES_ECANCELLED 24
struct pollfd { int fd; short events; short revents; };
struct tcp_info { uint32_t tcpi_total_retrans; uint32_t tcpi_data_segs_out; };
int inet_pton(int family, const char *text, void *address);

/* Not the offset, but the same names in the same places. */
#undef offsetof
#define offsetof(type, member) sizeof(((type *)0)->member)
