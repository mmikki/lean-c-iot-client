/*
 * The Linux PAL's name resolution, inside it (resolver.c): what pal_wait()
 * needs to drive c-ares.
 */
#ifndef IOTC_PAL_LINUX_RESOLVER_H
#define IOTC_PAL_LINUX_RESOLVER_H

#include <poll.h>

#include "iotc_pal_linux.h"

iotc_status_t iotc_pal_dns_init(iotc_pal_t *p);
void iotc_pal_dns_free(iotc_pal_t *p);
/* c-ares's sockets for poll(), at most IOTC_PAL_DNS_FDS: none unless a
 * lookup is under way. */
unsigned int iotc_pal_dns_fds(const iotc_pal_t *p, struct pollfd *out);
/* The wait's timeout, ms, shortened to c-ares's next timeout. */
int iotc_pal_dns_timeout(const iotc_pal_t *p, int ms);
/* What poll() saw on c-ares's sockets, and its timeouts that are due. */
void iotc_pal_dns_process(iotc_pal_t *p, const struct pollfd *fds, unsigned int n);

#endif /* IOTC_PAL_LINUX_RESOLVER_H */
