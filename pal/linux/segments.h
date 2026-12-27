/* The client's TCP segments (HLT-6), from the kernel: within the Linux PAL. */
#ifndef IOTC_PAL_LINUX_SEGMENTS_H
#define IOTC_PAL_LINUX_SEGMENTS_H

#include <stdbool.h>
#include <stdint.h>

/* The socket's segments sent with data, and those sent again. Also after
 * the connection has died, until the socket is closed. false: the kernel
 * doesn't say. */
bool iotc_pal_sock_segments(int sock, uint32_t *sent, uint32_t *resent);

#endif /* IOTC_PAL_LINUX_SEGMENTS_H */
