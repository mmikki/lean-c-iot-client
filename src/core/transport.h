/*
 * The transport under coreMQTT (api-design.md, section 12). Two implement
 * it, and a build links one:
 * - the TLS transport (step 4), on Mbed TLS over the PAL's socket;
 * - the plain transport, transport_plain.c, over the PAL's socket with no
 *   TLS, for unit tests only: TLS-4 forbids a release build without
 *   certificate checks, so CMake links it only into tests.
 * The state is struct NetworkContext, in iotc_private.h.
 *
 * PoC-2's rules, which keep coreMQTT from waiting (EVT-2):
 * - writev takes a whole MQTT packet into the send queue, or fails (-1) and
 *   takes nothing. It never returns 0, which would make coreMQTT call again
 *   until MQTT_SEND_TIMEOUT_MS. The queue goes to the socket as it takes
 *   data.
 * - recv returns what has arrived now, or 0.
 * - A failure is sticky: every call fails until the next connect.
 *
 * The connect step's replay mode is the core's (mqtt_conn.c), not the
 * transport's.
 */
#ifndef IOTC_TRANSPORT_H
#define IOTC_TRANSPORT_H

#include "iotc/iotc.h"

void iotc_transport_init(NetworkContext_t *n, iotc_pal_t *pal);

/* Start connecting the socket: 0, or -1. */
int iotc_transport_connect(NetworkContext_t *n, const iotc_addr_t *a, uint16_t port);
/* 0 when connected, IOTC_PAL_PENDING, or -1. */
int iotc_transport_connect_poll(NetworkContext_t *n);

typedef enum {
    IOTC_HS_DONE,       /* the handshake is complete */
    IOTC_HS_AGAIN,      /* a step was done: call again without waiting */
    IOTC_HS_WAIT,       /* wait for the socket */
    IOTC_HS_FAILED      /* see n->error */
} iotc_hs_t;

/* One step of the handshake (EVT-4). */
iotc_hs_t iotc_transport_handshake_step(NetworkContext_t *n);

/* coreMQTT's recv and writev (transport_interface.h). */
int32_t iotc_transport_recv(NetworkContext_t *n, void *buf, size_t len);
int32_t iotc_transport_writev(NetworkContext_t *n, TransportOutVector_t *v, size_t count);

/* Give the socket as much of the send queue as it takes now: 0, or -1. */
int iotc_transport_flush(NetworkContext_t *n);
size_t iotc_transport_tx_room(const NetworkContext_t *n);
bool iotc_transport_tx_pending(const NetworkContext_t *n);
/* Data held inside the transport that the socket's readiness can't show,
 * such as a decrypted TLS record: step again without waiting. */
bool iotc_transport_rx_pending(const NetworkContext_t *n);

/* Close cleanly, if the socket takes it now (TLS: close_notify). */
void iotc_transport_shutdown(NetworkContext_t *n);
/* Close at once. Safe when nothing is open. */
void iotc_transport_close(NetworkContext_t *n);

#endif /* IOTC_TRANSPORT_H */
