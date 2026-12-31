/*
 * The core's internal functions, shared between its files.
 */
#ifndef IOTC_CORE_H
#define IOTC_CORE_H

#include "iotc/iotc.h"
#include "iotc/iotc_module.h"

/* --- The connect step (D-14): mqtt_conn.c ---------------------------------
 *
 * MQTT_Connect() sends CONNECT and then waits for CONNACK. Its other work
 * is needed: it reads the server's limits from CONNACK, clears the
 * records of unacknowledged messages on a new session, marks the context as
 * connected and starts the keep-alive. So the connect is split:
 *
 * 1. iotc_mqtt_conn_start() sends CONNECT, made by coreMQTT's serializer in
 *    coreMQTT's own buffer, which is unused until connected.
 * 2. iotc_mqtt_conn_read() reads CONNACK as it arrives, over as many steps
 *    as it takes, and no further than its end: the server may send other
 *    packets right behind it.
 * 3. iotc_mqtt_conn_finish() does that other work. With MQTT 5, it gives the
 *    CONNACK to coreMQTT's parser and sets coreMQTT's context as
 *    MQTT_Connect() would, which test_connack_same.c and fuzz_connack.c
 *    compare. With MQTT 3.1.1, it calls MQTT_Connect() with the transport in
 *    replay mode: the CONNECT it sends again is discarded, and the CONNACK
 *    it reads is the one already received. It returns at once.
 *
 * coreMQTT's transport interface is these functions, which pass through to
 * the transport when no replay is set. */
int32_t iotc_mqtt_recv(NetworkContext_t *n, void *buf, size_t len);
int32_t iotc_mqtt_send(NetworkContext_t *n, const void *buf, size_t len);
int32_t iotc_mqtt_writev(NetworkContext_t *n, TransportOutVector_t *v, size_t count);

MQTTStatus_t iotc_mqtt_conn_start(iotc_t *c);
/* MQTTSuccess when all of CONNACK is in, MQTTNeedMoreBytes if not yet, or
 * MQTTRecvFailed or MQTTBadResponse. */
MQTTStatus_t iotc_mqtt_conn_read(iotc_mqtt_conn_t *c, NetworkContext_t *n);
/* As MQTT_Connect()'s status: MQTTSuccess, MQTTServerRefused, or another. */
MQTTStatus_t iotc_mqtt_conn_finish(iotc_t *c, bool *session_present);
/* The CONNACK's reason code, or 0xFF if none was read. MQTT 3.1.1's return
 * codes are given as MQTT 5's: 1 to 5 as 0x84, 0x85, 0x88, 0x86, 0x87. */
uint8_t iotc_mqtt_conn_reason_code(const iotc_mqtt_conn_t *c);
/* Put coreMQTT back to "not connected" without sending anything, after the
 * connection is lost: coreMQTT 5 refuses MQTT_Connect() otherwise. */
void iotc_mqtt_conn_reset(MQTTContext_t *ctx, NetworkContext_t *n);

/* --- Reading, bounded by the room to send (mqtt_conn.c, session.c) --------
 *
 * One MQTT_ProcessLoop() handles every packet in what it reads, and answers
 * each QoS 1 PUBLISH with a 4-byte PUBACK, which must fit the send queue
 * (transport.h). A QoS 1 PUBLISH is at least 8 bytes, so a read of 2 * k
 * bytes needs at most k bytes of PUBACKs. coreMQTT's recv reads at most
 * 2 * (room - IOTC_ACK_ROOM) bytes, which keeps IOTC_ACK_ROOM for a
 * PINGREQ and the rounding; MQTT_ProcessLoop() runs only with at least
 * IOTC_READ_ROOM free. */
#define IOTC_ACK_ROOM 8U
#define IOTC_READ_ROOM 16U   /* 2 * IOTC_ACK_ROOM */

/* --- The connection's states: conn.c -------------------------------------- */

/* A connection attempt or the connection failed: close, fail what is in
 * flight, and back off. detail goes to the log. */
void iotc_conn_fail(iotc_t *c, iotc_reason_t why, iotc_detail_t detail);
/* coreMQTT failed: the connection is lost, with coreMQTT's status logged. */
void iotc_conn_fail_mqtt(iotc_t *c, MQTTStatus_t status);
/* Each step: count what the clock would forget as it wraps, how long the
 * kept publishes have waited. */
void iotc_session_age(iotc_t *c);

/* Whether trying again soon may help after this MQTT 5 reason code. */
bool iotc_retry_helps(uint8_t code);
/* A refusal that retrying won't fix: a reconnect soon after waits the
 * refused delay (CONN-9). */
void iotc_conn_refused(iotc_t *c);
/* Keep the server's reason for ending the connection, for the event. */
void iotc_conn_server_reason(iotc_t *c, const iotc_server_reason_t *r);
/* iotc_disconnect()'s work, in the loop. */
void iotc_conn_disconnect(iotc_t *c);

/* From idle or backoff: start resolving. */
void iotc_conn_start(iotc_t *c);
/* The state's work for this step. */
void iotc_conn_step(iotc_t *c);
/* The state's deadline, if it has one. */
bool iotc_conn_deadline(const iotc_t *c, uint32_t *deadline_ms);

/* --- The session: session.c ------------------------------------------------ */

/* coreMQTT's callback, MQTTEventCallback_t, which differs by version. */
#if IOTC_MQTT_V311
void iotc_session_on_packet(MQTTContext_t *ctx, MQTTPacketInfo_t *packet, MQTTDeserializedInfo_t *info);
#else
bool iotc_session_on_packet(MQTTContext_t *ctx, MQTTPacketInfo_t *packet, MQTTDeserializedInfo_t *info,
                            MQTTSuccessFailReasonCode_t *ack_reason, MQTTPropBuilder_t *ack_props,
                            MQTTPropBuilder_t *props);
#endif
/* coreMQTT's buffer holds the start of a packet too large for it: drop the
 * rest as it arrives (MQTT-8). false if the buffer holds no such start. */
bool iotc_session_drop_too_large(iotc_t *c);
/* The next bytes of the packet being dropped, after its length: its packet
 * ID is somewhere in them, or in later ones. */
void iotc_mqtt_drop_read(NetworkContext_t *n, const uint8_t *b, size_t len);
/* The connected state's step: read and handle what arrived. */
void iotc_session_step(iotc_t *c);
/* The queued commands, in every state: when not connected, they fail. */
void iotc_session_commands(iotc_t *c);
/* Publish now: false if it must wait for room, else done, its result to
 * come as IOTC_EV_PUBLISHED. The id and QoS 1 place are taken already.
 * module: a module's own, which passes the gate, also when sent again. */
bool iotc_session_publish(iotc_t *c, const iotc_cmd_t *cmd, bool module);
/* The keep-alive's and the acknowledgements' next deadline, if any. */
bool iotc_session_deadline(const iotc_t *c, uint32_t *deadline_ms);
/* The connection is gone: fail what is in flight, or keep it for a
 * persistent session. */
void iotc_session_lost(iotc_t *c);
/* Connected: send again what the session needs (MQTT-6). */
void iotc_session_resume(iotc_t *c, bool session_present);
/* Whether a publish fits the send queue and the server's limit. */
bool iotc_publish_fits(const iotc_t *c, const iotc_msg_t *m);
/* Whether m fits the send buffer but not the server it is connected to:
 * its Maximum Packet Size, from CONNACK (MQTT 5), is lower than the packet.
 * False when not connected, and with MQTT 3.1.1. */
bool iotc_publish_over_server(const iotc_t *c, const iotc_msg_t *m);

/* --- Modules' hooks: modules.c ---------------------------------------------- */

void iotc_modules_connected(iotc_t *c, bool session_present);
void iotc_modules_disconnected(iotc_t *c);
void iotc_modules_event(iotc_t *c, const iotc_event_t *e);
bool iotc_modules_let_in(const iotc_t *c, const iotc_sub_t *s);
/* Step the modules; false if none has a deadline, else the earliest. */
bool iotc_modules_step(iotc_t *c, uint32_t *deadline);

/* --- Cloud profiles: src/profiles/ (CLOUD-1, CLOUD-2) ------------------- */

struct iotc_profile {
    uint16_t topic_max;         /* bytes in a topic name or filter */
    uint8_t slashes_max;        /* '/' in a topic name or filter: its levels less one */
    uint16_t client_id_max;     /* bytes */
    uint16_t keep_alive_min;    /* a shorter one is raised to this, as the server does */
    uint16_t keep_alive_max;    /* a longer one, or 0 when min isn't, is this */
    uint32_t payload_max;       /* bytes */
    const char *alpn;           /* for port 443 (CONN-7, step 4), or NULL */
    uint16_t publish_per_s;     /* publishes a second on one connection, both ways; 0: no limit */
};

/* --- The command queue and the subscription list: queue.c ------------------- */

/* MQTT's rules, and the profile's limits if p isn't NULL (MQTT-10). */
bool iotc_topic_name_ok(const iotc_profile_t *p, const char *t, size_t len);
bool iotc_topic_filter_ok(const iotc_profile_t *p, const char *f, size_t len);
/* A publish's checks: IOTC_OK, or what iotc_publish() returns for it. */
iotc_status_t iotc_publish_check(const iotc_t *c, const iotc_msg_t *m);
/* A publish's properties, as iotc_publish() checks them; NULL is. */
bool iotc_props_ok(const iotc_props_t *p);
/* Well-formed UTF-8 without U+0000 (MQTT 5, 1.5.4). */
bool iotc_utf8_ok(const uint8_t *s, size_t len);
/* Under the lock: an id, and a QoS 1 place; false if none is free. The
 * last place is a module's only (IOTC_QOS1_PLACES). */
bool iotc_publish_take(iotc_t *c, uint8_t qos, bool module, uint32_t *id);
/* What the application may publish (MQTT-12): cfg.limit's defaults, and the
 * whole reserve. */
void iotc_limit_init(iotc_t *c);
/* Each step: say when the application goes over it, and when that is over.
 * True while it is, with the time to look again. */
bool iotc_limit_step(iotc_t *c, uint32_t *deadline_ms);
/* Give back a QoS 1 place taken but not used. Takes the lock. */
void iotc_publish_untake(iotc_t *c, uint8_t qos);
/* The oldest command, left in the queue, or false if there is none. */
bool iotc_queue_peek(iotc_t *c, iotc_cmd_t *out);
void iotc_queue_pop(iotc_t *c);
void iotc_subs_append(iotc_t *c, iotc_sub_t *s);
void iotc_subs_remove(iotc_t *c, iotc_sub_t *s);

/* --- Events and logs: events.c -------------------------------------------- */

/* To the application's callback. */
void iotc_emit(iotc_t *c, const iotc_event_t *e);

/* iotc_log(), IOTC_LOG_ON() and the IOTC_F_ fields are in iotc_module.h,
 * for modules too. */

/* The same as functions, for tests and tools. */
iotc_log_field_t iotc_field_u32(iotc_log_key_t key, uint32_t v);
iotc_log_field_t iotc_field_i32(iotc_log_key_t key, int32_t v);
iotc_log_field_t iotc_field_str(iotc_log_key_t key, const char *s);
iotc_log_field_t iotc_field_bool(iotc_log_key_t key, bool v);
iotc_log_field_t iotc_field_name(iotc_log_key_t key, uint32_t v);

#endif /* IOTC_CORE_H */
