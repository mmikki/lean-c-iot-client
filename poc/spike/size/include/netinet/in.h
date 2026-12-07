/* Code-size build only: see sys/socket.h. */
#ifndef SIZE_NETINET_IN_H
#define SIZE_NETINET_IN_H

#include <stdint.h>
#include <sys/socket.h>

struct in_addr {
    uint32_t s_addr;
};

struct sockaddr_in {
    sa_family_t sin_family;
    uint16_t sin_port;
    struct in_addr sin_addr;
    unsigned char sin_zero[8];
};

#define IPPROTO_TCP 6
#define INET_ADDRSTRLEN 16
#define htons(x) ((uint16_t) (((uint16_t) (x) << 8) | ((uint16_t) (x) >> 8)))

#endif
