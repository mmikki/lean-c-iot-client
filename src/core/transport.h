/*
 * The transport under coreMQTT (api-design.md, section 12). Two implement
 * it, and a build links one:
 * - the TLS transport, src/tls/transport_tls.c, on Mbed TLS over the PAL's
 *   socket. Its Mbed TLS state is static: one TLS connection per program,
 *   as there is one identity (identity.h);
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

/* From iotc_init(), after the identity: IOTC_OK, or IOTC_E_ARG if the
 * configuration can't make a connection, such as no trust anchors that
 * parse (TLS-4). The anchors are kept, not copied, as the rest of cfg. */
iotc_status_t iotc_transport_init(NetworkContext_t *n, iotc_pal_t *pal, const iotc_config_t *cfg);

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

/* After a failure, what kind it was: IOTC_REASON_TLS_VERIFY for the
 * server's certificate, IOTC_REASON_TLS_REFUSED for a fatal alert from the
 * server that refuses the client (CONN-10), IOTC_REASON_TLS_ALERT for any
 * other, IOTC_REASON_TLS_MEMORY if Mbed TLS's pool ran out,
 * IOTC_REASON_TLS_RECORD if what the server sent doesn't fit the receive
 * buffer,
 * IOTC_REASON_TLS for any other TLS failure, or IOTC_REASON_NONE
 * if it wasn't TLS's: the socket's. n->error has the code, or the alert's
 * number. */
iotc_reason_t iotc_transport_reason(const NetworkContext_t *n);
/* Whether a fatal alert refuses the client's certificate or access, so
 * that retrying won't help (CONN-10): handshake_failure, bad_certificate,
 * unsupported_certificate, certificate_revoked, certificate_expired,
 * certificate_unknown, unknown_ca, access_denied, certificate_required. */
bool iotc_transport_alert_refuses(int alert);
/* The TLS version agreed, 0x0303 (1.2) or 0x0304 (1.3), once the handshake
 * is over on an open connection; else 0 (REG-10). */
uint16_t iotc_transport_tls_version(const NetworkContext_t *n);
/* What the plain transport reports as the TLS version, for tests: 0, no
 * TLS, unless a test sets it. */
extern uint16_t iotc_transport_plain_tls_version;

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
