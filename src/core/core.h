/*
 * The core's internal functions, shared between its files.
 */
#ifndef IOTC_CORE_H
#define IOTC_CORE_H

#include "iotc/iotc.h"

/* --- The connect step (D-14): mqtt_conn.c ---------------------------------
 *
 * MQTT_Connect() sends CONNECT and then waits for CONNACK. Its other work
 * the core keeps: it reads the server's limits from CONNACK, clears the
 * records of unacknowledged messages on a new session, marks the context as
 * connected and starts the keep-alive. So the connect is split:
 *
 * 1. iotc_mqtt_conn_start() sends CONNECT, made by coreMQTT's serializer in
 *    coreMQTT's own buffer, which is unused until connected.
 * 2. iotc_mqtt_conn_read() reads CONNACK as it arrives, over as many steps
 *    as it takes, and no further than its end: the server may send other
 *    packets right behind it.
 * 3. iotc_mqtt_conn_finish() calls MQTT_Connect() with the transport in
 *    replay mode: the CONNECT it sends again is discarded, and the CONNACK
 *    it reads is the one already received. It returns at once.
 *
 * coreMQTT's transport interface is these replaying functions, which pass
 * through to the transport when no replay is set. */
int32_t iotc_mqtt_recv(NetworkContext_t *n, void *buf, size_t len);
int32_t iotc_mqtt_send(NetworkContext_t *n, const void *buf, size_t len);
int32_t iotc_mqtt_writev(NetworkContext_t *n, TransportOutVector_t *v, size_t count);

MQTTStatus_t iotc_mqtt_conn_start(iotc_mqtt_conn_t *c, MQTTContext_t *ctx, NetworkContext_t *n,
                                  const MQTTConnectInfo_t *info, const MQTTPropBuilder_t *props);
/* MQTTSuccess when all of CONNACK is in, MQTTNeedMoreBytes if not yet, or
 * MQTTRecvFailed or MQTTBadResponse. */
MQTTStatus_t iotc_mqtt_conn_read(iotc_mqtt_conn_t *c, NetworkContext_t *n);
/* MQTT_Connect()'s status: MQTTSuccess, MQTTServerRefused, or another. */
MQTTStatus_t iotc_mqtt_conn_finish(const iotc_mqtt_conn_t *c, MQTTContext_t *ctx, NetworkContext_t *n,
                                   const MQTTConnectInfo_t *info, MQTTPropBuilder_t *props,
                                   bool *session_present);
/* The CONNACK's reason code, or 0xFF if none was read. */
uint8_t iotc_mqtt_conn_reason_code(const iotc_mqtt_conn_t *c);
/* Put coreMQTT back to "not connected" without sending anything, after the
 * connection is lost: coreMQTT 5 refuses MQTT_Connect() otherwise. */
void iotc_mqtt_conn_reset(MQTTContext_t *ctx, NetworkContext_t *n);

/* --- The connection's states: conn.c -------------------------------------- */

/* From idle or backoff: start resolving. */
void iotc_conn_start(iotc_t *c);
/* The state's work for this step. */
void iotc_conn_step(iotc_t *c);
/* The state's deadline, if it has one. */
bool iotc_conn_deadline(const iotc_t *c, uint32_t *deadline_ms);

/* --- Events and logs: events.c -------------------------------------------- */

const char *iotc_state_name(iotc_conn_state_t s);
const char *iotc_reason_name(iotc_reason_t r);

/* To the application's callback. */
void iotc_emit(iotc_t *c, const iotc_event_t *e);

/* One log event (LOG-2): docs/log-events.md lists them. */
void iotc_log(iotc_t *c, iotc_log_level_t level, const char *event, const iotc_log_field_t *fields,
              uint8_t n_fields);

/* Fields, for iotc_log(). */
iotc_log_field_t iotc_field_u32(const char *key, uint32_t v);
iotc_log_field_t iotc_field_i32(const char *key, int32_t v);
iotc_log_field_t iotc_field_str(const char *key, const char *s);
iotc_log_field_t iotc_field_bool(const char *key, bool v);

#endif /* IOTC_CORE_H */
