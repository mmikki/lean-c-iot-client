/*
 * The Linux PAL's HTTP CONNECT proxy (CONN-8): proxy.c, for
 * iotc_pal_linux.c and resolver.c only.
 */
#ifndef IOTC_PAL_LINUX_PROXY_H
#define IOTC_PAL_LINUX_PROXY_H

#include <stdbool.h>
#include <stdint.h>

#include "iotc_pal_linux.h"

/* From the configuration: IOTC_OK, or IOTC_E_ARG for a proxy address or
 * credentials that can't work. */
iotc_status_t iotc_pal_proxy_init(iotc_pal_t *p);
/* pal_sock_connect() has started connecting to the proxy, for a tunnel to
 * the client's port. */
void iotc_pal_proxy_connecting(iotc_pal_t *p, uint16_t target_port);
/* Still connecting to the proxy itself. */
bool iotc_pal_proxy_tcp_phase(const iotc_pal_t *p);
/* Connected to the proxy: the request and the reply, as far as they go
 * now. 0 when the tunnel is open, IOTC_PAL_PENDING, or IOTC_PAL_ERROR. */
int iotc_pal_proxy_connect_poll(iotc_pal_t *p);
/* What pal_wait() waits for on the socket: what the exchange needs, while
 * it lasts, or else want. */
unsigned int iotc_pal_proxy_want(const iotc_pal_t *p, unsigned int want);
/* The socket closed: the exchange ends, and its buffer is cleared. */
void iotc_pal_proxy_closed(iotc_pal_t *p);

#endif /* IOTC_PAL_LINUX_PROXY_H */
