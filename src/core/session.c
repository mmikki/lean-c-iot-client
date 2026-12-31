/*
 * The connected state's work (api-design.md, section 12, step 3b): what
 * arrives, through coreMQTT's MQTT_ProcessLoop(), and the commands from
 * the queue: publishes at QoS 0 and 1, subscribes and unsubscribes. Also
 * the keep-alive's deadlines, the acknowledgements' time limits (CONN-4),
 * and dropping a packet too large for the buffer (MQTT-8).
 *
 * After a lost connection (MQTT-6, step 3c): with a persistent session,
 * unacknowledged QoS 1 publishes are kept, and sent again when the next
 * connection resumes the session, or published again as new ones if the
 * server lost it. With a clean session they fail. The application's wait
 * for the gate, as its new ones do (REG-8). Subscriptions are made
 * again whenever the server has no session.
 */
#include <string.h>

#include "core.h"
#include "mqtt_api.h"
#include "core_mqtt_config_defaults.h"   /* the keep-alive's times */
#include "core_mqtt_state.h"             /* MQTT_PublishToResend() */
#include "iotc_time.h"
#include "transport.h"

#define DAY_MS 86400000

static void publish_info(const iotc_msg_t *m, MQTTPublishInfo_t *info);

/* What is left of a publish's expiry now, in *left_s, 0 if it has none;
 * false if it ran out (FWD-13). Counted from iotc_publish(), whose time
 * another task may have read a little after the step's, and the whole days
 * iotc_session_age() has taken off it. */
static bool expiry_left(const iotc_t *c, const iotc_msg_t *m, uint32_t taken_ms, uint16_t days, uint32_t *left_s)
{
    uint32_t waited_s = (int32_t)(c->now_ms - taken_ms) > 0 ? (c->now_ms - taken_ms) / 1000U : 0U;

    waited_s += (uint32_t)days * 86400U;

    *left_s = 0;
    if (m->props == NULL || m->props->expiry_s == 0U) {
        return true;
    }
    if (waited_s >= m->props->expiry_s) {
        return false;
    }
    *left_s = m->props->expiry_s - waited_s;
    return true;
}
static bool do_sub(iotc_t *c, const iotc_cmd_t *cmd);
static void resend(iotc_t *c);
static void resubscribe(iotc_t *c);
static void resubscribed_if_done(iotc_t *c);

/* The client around coreMQTT's context. */
static iotc_t *client_of(MQTTContext_t *ctx)
{
    return (iotc_t *)((char *)ctx - offsetof(iotc_t, mqtt));
}

/* A message's result: every one comes through here, and is counted. */
static void emit_published(iotc_t *c, uint32_t id, iotc_pub_result_t result, iotc_fail_t why,
                           const iotc_server_reason_t *server)
{
    iotc_event_t e;

    if (result == IOTC_PUB_SENT || result == IOTC_PUB_ACKNOWLEDGED) {
        c->stats.published++;
    } else {
        c->stats.not_published++;
    }

    memset(&e, 0, sizeof(e));
    e.type = IOTC_EV_PUBLISHED;
    e.u.published.id = id;
    e.u.published.result = result;
    e.u.published.why = (uint8_t)why;
    if (server != NULL) {
        e.u.published.server = *server;
    }
    iotc_emit(c, &e);
}

static void emit_sub(iotc_t *c, iotc_cmd_type_t type, iotc_sub_t *s, bool ok, uint8_t granted, iotc_fail_t why,
                     const iotc_server_reason_t *server)
{
    iotc_event_t e;

    memset(&e, 0, sizeof(e));
    e.type = type == IOTC_CMD_UNSUBSCRIBE ? IOTC_EV_UNSUBSCRIBED : IOTC_EV_SUBSCRIBED;
    e.u.subscription.sub = s;
    e.u.subscription.ok = ok;
    e.u.subscription.granted_qos = granted;
    e.u.subscription.why = (uint8_t)why;
    if (server != NULL) {
        e.u.subscription.server = *server;
    }
    iotc_emit(c, &e);
}

/* --- The waits, for the peaks (HLT-3) ------------------------------------------- */

/* How long since then. Less than 1 ms counts as 1: 0 is "not measured". */
static uint32_t waited_ms(const iotc_t *c, uint32_t since_ms)
{
    uint32_t ms = c->now_ms - since_ms;

    return ms != 0U ? ms : 1U;
}

/* A publish's PUBACK came, or is overdue. */
static void ack_waited(iotc_t *c, const iotc_slot_t *s)
{
    uint32_t ms = waited_ms(c, s->sent_ms);

    if (ms > c->peaks.ack_max_ms) {
        c->peaks.ack_max_ms = ms;
    }
}

static void ping_answered(iotc_t *c)
{
    uint32_t ms = waited_ms(c, c->mqtt.pingReqSendTimeMs);

    if (ms > c->peaks.rtt_max_ms) {
        c->peaks.rtt_max_ms = ms;
    }
    if (c->peaks.rtt_min_ms == 0U || ms < c->peaks.rtt_min_ms) {
        c->peaks.rtt_min_ms = ms;
    }
}

/* Why coreMQTT refused to send. The transport failed, or, since the client
 * checks the rest before, what the server's CONNACK doesn't allow: QoS 1,
 * retain or a wildcard. */
static iotc_fail_t send_refused(const iotc_t *c)
{
    return c->net.failed ? IOTC_FAIL_SEND : IOTC_FAIL_NOT_ALLOWED;
}

/* --- What arrives ---------------------------------------------------------------- */

#if IOTC_MQTT_V311
/* MQTT 3.1.1 has reason codes only in SUBACK, the same values as MQTT 5's,
 * and no Reason String. */
static void server_reason(const MQTTPacketInfo_t *packet, iotc_server_reason_t *out)
{
    uint8_t *codes = NULL;
    size_t n = 0;

    memset(out, 0, sizeof(*out));
    if ((packet->type & 0xF0U) == MQTT_PACKET_TYPE_SUBACK &&
        MQTT_GetSubAckStatusCodes(packet, &codes, &n) == MQTTSuccess && n > 0U) {
        out->code = codes[0];
    }
}
#else
/* A packet's properties the client reads, skipping the others (UP-3's
 * workaround below): for an acknowledgement, CONNACK or DISCONNECT
 * (server), its Reason String, the first kept, and a Server Reference; for
 * a received PUBLISH (rx), those of FWD-13. True if it read a Server
 * Reference (server) or one of FWD-13's (rx). Reading stops at the first
 * property that can't be read. One walk for both, to keep the code small
 * (MEM-2).
 *
 * Workaround for coreMQTT 5.0.2 (docs/upstream-issues.md, UP-3): for an
 * incoming acknowledgement, DISCONNECT or PUBLISH, the property buffer's
 * end (currentIndex) is left at 0, so the getters would see no
 * properties. A copy with its end set is read instead. */
static bool read_props(const MQTTPropBuilder_t *props, iotc_server_reason_t *server, iotc_props_t *rx)
{
    MQTTPropBuilder_t p;
    size_t index = 0;
    uint8_t type;
    bool found = false;

    if (props == NULL || props->pBuffer == NULL) {
        return false;
    }
    p = *props;
    if (p.currentIndex == 0U) {
        p.currentIndex = p.bufferLength;
    }
    while (MQTT_GetNextPropertyType(&p, &index, &type) == MQTTSuccess) {
        MQTTStatus_t st;
        const char *text = NULL;
        size_t len = 0;

        if (server != NULL && type == MQTT_REASON_STRING_ID) {
            st = MQTTPropGet_ReasonString(&p, &index, &text, &len);
            if (st == MQTTSuccess && server->string == NULL) {
                server->string = text;
                server->string_len = (uint16_t)(len > UINT16_MAX ? UINT16_MAX : len);
            }
        } else if (server != NULL && type == MQTT_SERVER_REF_ID) {
            st = MQTTPropGet_ServerRef(&p, &index, &text, &len);
            found = found || st == MQTTSuccess;
        } else if (rx != NULL && type == MQTT_PAYLOAD_FORMAT_ID) {
            st = MQTTPropGet_PayloadFormatIndicator(&p, &index, &rx->payload_format);
            found = found || st == MQTTSuccess;
        } else if (rx != NULL && type == MQTT_MSG_EXPIRY_ID) {
            st = MQTTPropGet_MessageExpiryInterval(&p, &index, &rx->expiry_s);
            found = found || st == MQTTSuccess;
        } else if (rx != NULL && type == MQTT_CONTENT_TYPE_ID) {
            st = MQTTPropGet_ContentType(&p, &index, &rx->content_type, &len);
            rx->content_type_len = (uint16_t)(len > UINT16_MAX ? UINT16_MAX : len);
            found = found || st == MQTTSuccess;
        } else {
            st = MQTT_SkipNextProperty(&p, &index);
        }
        if (st != MQTTSuccess) {
            break;
        }
    }
    return found;
}

/* The server's reason code and Reason String (MQTT-1); true if it named
 * another server (Server Reference), which is never followed (CONN-11). */
static bool server_reason(const MQTTDeserializedInfo_t *info, const MQTTPropBuilder_t *props,
                          iotc_server_reason_t *out)
{
    memset(out, 0, sizeof(*out));
    if (info->pReasonCode != NULL && info->pReasonCode->reasonCode != NULL &&
        info->pReasonCode->reasonCodeLength > 0U) {
        out->code = info->pReasonCode->reasonCode[0];
    }
    return read_props(props, out, NULL);
}

/* The server named another server, in its CONNACK or DISCONNECT: said,
 * and not followed (CONN-11). The device connects only where the
 * integrator configured it, with the trust configured: a server-given
 * address, which TLS would check by its own name, could hand the device,
 * its control and its data to whoever holds a certificate the trust
 * anchors accept (cloud-interop.md, question 6). Its text, the server's,
 * isn't logged. */
static void server_named_another(iotc_t *c, uint8_t code)
{
    if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
        const iotc_log_field_t f[1] = {
            IOTC_F_U32(IOTC_KEY_REASON_CODE, code),
        };

        iotc_log(c, IOTC_LOG_WARN, IOTC_LOG_MQTT_SERVER_REFERENCE, f, 1);
    }
}

#endif


/* A message the gate keeps out (REG-15): acknowledged, as coreMQTT does
 * when this returns, and not delivered. The topic isn't logged, as it may
 * name the device's data. */
static void gated(iotc_t *c, const MQTTPublishInfo_t *p)
{
    c->stats.gated++;
    if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
        const iotc_log_field_t f[3] = {
            IOTC_F_U32(IOTC_KEY_TOPIC_LEN, (uint32_t)p->topicNameLength),
            IOTC_F_U32(IOTC_KEY_QOS, (uint32_t)p->qos),
            IOTC_F_BOOL(IOTC_KEY_RETAIN, p->retain),
        };

        iotc_log(c, IOTC_LOG_WARN, IOTC_LOG_MQTT_GATED, f, 3);
    }
}

/* To the first subscription whose filter matches (api-design.md, 4.3),
 * if the gate lets it in. iotc_subscribe() has checked that a filter is at
 * most topic_max long, which fits 16 bits: coreMQTT 2.3.1 takes no more. */
static void on_publish(iotc_t *c, const MQTTPublishInfo_t *p, const iotc_props_t *props)
{

    c->stats.received++;
    for (iotc_sub_t *s = c->subs; s != NULL; s = s->next_) {
        bool match = false;
        if (MQTT_MatchTopic(p->pTopicName, p->topicNameLength, s->filter, (uint16_t)strlen(s->filter), &match) ==
                MQTTSuccess &&
            match) {
            iotc_rx_msg_t m;

            if (!iotc_modules_let_in(c, s)) {
                gated(c, p);
                return;
            }
            m.topic = (const uint8_t *)p->pTopicName;
            m.topic_len = (uint16_t)p->topicNameLength;
            m.payload = (const uint8_t *)p->pPayload;
            m.payload_len = p->payloadLength;
            m.qos = (uint8_t)p->qos;
            m.retain = p->retain;
            m.dup = p->dup;
            m.props = props;
            s->on_message(s->ctx, &m);
            return;
        }
    }
    if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
        const iotc_log_field_t f[1] = {
            IOTC_F_U32(IOTC_KEY_TOPIC_LEN, (uint32_t)p->topicNameLength),
        };

        iotc_log(c, IOTC_LOG_WARN, IOTC_LOG_MQTT_UNMATCHED, f, 1);
    }
}

/* A refused operation (CONN-9): the application is told, and the next
 * reconnect, if one follows soon, waits the refused delay. */
static void refused(iotc_t *c, iotc_operation_t op, const iotc_server_reason_t *server)
{
    iotc_event_t e;

    iotc_conn_refused(c);
    if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
        const iotc_log_field_t f[2] = {
            IOTC_F_NAME(IOTC_KEY_OPERATION, (uint32_t)op),
            IOTC_F_U32(IOTC_KEY_REASON_CODE, server->code),
        };

        iotc_log(c, IOTC_LOG_WARN, IOTC_LOG_MQTT_REFUSED, f, 2);
    }
    memset(&e, 0, sizeof(e));
    e.type = IOTC_EV_REFUSED;
    e.u.refused.operation = op;
    e.u.refused.server = *server;
    iotc_emit(c, &e);
}

static void on_puback(iotc_t *c, uint16_t packet_id, const iotc_server_reason_t *server)
{
    for (size_t i = 0; i < IOTC_QOS1_PLACES; i++) {
        iotc_slot_t *s = &c->slots[i];
        if (s->used && !s->send && s->packet_id == packet_id) {
            uint32_t id = s->id;
            bool ok = server->code < 0x80U;
            s->used = false;
            iotc_publish_untake(c, 1U);
            ack_waited(c, s);
            emit_published(c, id, ok ? IOTC_PUB_ACKNOWLEDGED : IOTC_PUB_REFUSED, IOTC_FAIL_NONE, server);
            if (!ok) {
                refused(c, IOTC_OP_PUBLISH, server);
            }
            return;
        }
    }
}

/* unsub: an UNSUBACK, else a SUBACK. */
static void on_sub_ack(iotc_t *c, bool unsub, uint16_t packet_id, const iotc_server_reason_t *server)
{
    for (size_t i = 0; i < IOTC_SUB_IN_FLIGHT; i++) {
        iotc_sub_pending_t *p = &c->sub_pending[i];
        if (p->sub != NULL && (p->type == IOTC_CMD_UNSUBSCRIBE) == unsub && p->packet_id == packet_id) {
            iotc_sub_t *s = p->sub;
            iotc_cmd_type_t type = p->type;
            bool ok = server->code < 0x80U;
            p->sub = NULL;
            if (type == IOTC_CMD_RESUBSCRIBE && ok) {
                c->resub_ok++;
            }
            if (!ok || unsub) {
                iotc_subs_remove(c, s);
            }
            /* A subscription made again is the client's own business,
             * unless the server now refuses it. */
            if (type != IOTC_CMD_RESUBSCRIBE || !ok) {
                emit_sub(c, type, s, ok, ok && !unsub ? server->code : 0U, IOTC_FAIL_NONE, server);
            }
            if (!ok) {
                refused(c, unsub ? IOTC_OP_UNSUBSCRIBE : IOTC_OP_SUBSCRIBE, server);
            }
            if (type == IOTC_CMD_RESUBSCRIBE) {
                resubscribed_if_done(c);
            }
            return;
        }
    }
}

/* An acknowledgement or DISCONNECT, with the server's reason. */
static void on_ack(iotc_t *c, uint8_t type, uint16_t packet_id, const iotc_server_reason_t *server)
{
    switch (type) {
    case MQTT_PACKET_TYPE_PUBACK:
        on_puback(c, packet_id, server);
        break;
    case MQTT_PACKET_TYPE_SUBACK:
        on_sub_ack(c, false, packet_id, server);
        break;
    case MQTT_PACKET_TYPE_UNSUBACK:
        on_sub_ack(c, true, packet_id, server);
        break;
    case MQTT_PACKET_TYPE_DISCONNECT:
        /* Kept for IOTC_EV_DISCONNECTED: the step ends the connection. */
        iotc_conn_server_reason(c, server);
        if (!iotc_retry_helps(server->code)) {
            iotc_conn_refused(c);
        }
        break;
    default:
        break;   /* PINGRESP */
    }
}

/* coreMQTT's callback, inside MQTT_ProcessLoop(). The application's
 * callbacks it leads to may only queue commands, never call coreMQTT.
 * Its parameters are MQTTEventCallback_t's, so they can't be const. */
// cppcheck-suppress-begin constParameterPointer
#if IOTC_MQTT_V311
void iotc_session_on_packet(MQTTContext_t *ctx, MQTTPacketInfo_t *packet, MQTTDeserializedInfo_t *info)
{
    iotc_t *c = client_of(ctx);
    iotc_server_reason_t server;
    uint8_t type = packet->type & 0xF0U;

    if (type == MQTT_PACKET_TYPE_PUBLISH) {
        if (info->pPublishInfo != NULL) {
            on_publish(c, info->pPublishInfo, NULL);
        }
        return;
    }
    server_reason(packet, &server);
    on_ack(c, type, info->packetIdentifier, &server);
}
#else
bool iotc_session_on_packet(MQTTContext_t *ctx, MQTTPacketInfo_t *packet, MQTTDeserializedInfo_t *info,
                            MQTTSuccessFailReasonCode_t *ack_reason, MQTTPropBuilder_t *ack_props,
                            MQTTPropBuilder_t *props)
{
    iotc_t *c = client_of(ctx);
    iotc_server_reason_t server;
    uint8_t type = packet->type & 0xF0U;

    (void)ack_reason;   /* left alone: coreMQTT's PUBACK stays 4 bytes */
    (void)ack_props;
    if (type == MQTT_PACKET_TYPE_PUBLISH) {
        if (info->pPublishInfo != NULL) {
            iotc_props_t rx;

            memset(&rx, 0, sizeof(rx));
            on_publish(c, info->pPublishInfo, read_props(props, NULL, &rx) ? &rx : NULL);
        }
        return true;
    }
    if (server_reason(info, props, &server) &&
        (type == MQTT_PACKET_TYPE_CONNACK || type == MQTT_PACKET_TYPE_DISCONNECT)) {
        /* coreMQTT gives a CONNACK's code only in its own record. */
        server_named_another(c, type == MQTT_PACKET_TYPE_CONNACK ? iotc_mqtt_conn_reason_code(&c->conn) : server.code);
    }
    on_ack(c, type, info->packetIdentifier, &server);
    return true;
}
#endif
// cppcheck-suppress-end constParameterPointer

/* coreMQTT 5.0.2 fails to read a packet larger than its buffer, and 2.3.1
 * tries to drop it in one call (mqtt_conn.c): either way the core drops it
 * and goes on (MQTT-8). */
bool iotc_session_drop_too_large(iotc_t *c)
{
    const uint8_t *b = c->buffer;
    size_t have = c->mqtt.index;
    uint32_t remaining = 0;
    uint32_t multiplier = 1;
    size_t i;
    uint32_t total;
    iotc_event_t e;

    for (i = 1; i < have && i <= 4U; i++) {
        remaining += (uint32_t)(b[i] & 0x7FU) * multiplier;
        if ((b[i] & 0x80U) == 0U) {
            break;
        }
        multiplier *= 128U;
    }
    if (i >= have || i > 4U) {
        return false;
    }
    total = (uint32_t)i + 1U + remaining;
    if (total <= sizeof(c->buffer) || total < have) {
        return false;
    }
    c->net.discard = total - (uint32_t)have;
    c->net.drop_ack = (b[0] & 0xF6U) == (MQTT_PACKET_TYPE_PUBLISH | 0x02U);   /* QoS 1, sent again or not */
    c->net.drop_pos = 0;
    c->net.drop_topic = 0;
    c->net.drop_id = 0;
    iotc_mqtt_drop_read(&c->net, &b[i + 1U], have - i - 1U);
    c->mqtt.index = 0;
    c->stats.dropped++;

    if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
        const iotc_log_field_t f[1] = {
            IOTC_F_U32(IOTC_KEY_BYTES, total),
        };

        iotc_log(c, IOTC_LOG_WARN, IOTC_LOG_MQTT_DROPPED, f, 1);
    }
    memset(&e, 0, sizeof(e));
    e.type = IOTC_EV_DROPPED;
    e.u.dropped.packet_len = total;
    iotc_emit(c, &e);
    return true;
}

static bool acks_overdue(iotc_t *c)
{
    for (size_t i = 0; i < IOTC_QOS1_PLACES; i++) {
        if (c->slots[i].used && !c->slots[i].send &&
            iotc_time_reached(c->now_ms, c->slots[i].sent_ms + IOTC_ACK_TIMEOUT_MS)) {
            ack_waited(c, &c->slots[i]);   /* else the worst wait would never show */
            iotc_conn_fail(c, IOTC_REASON_LOST, IOTC_DETAIL_PUBACK_TIMEOUT);
            return true;
        }
    }
    for (size_t i = 0; i < IOTC_SUB_IN_FLIGHT; i++) {
        const iotc_sub_pending_t *p = &c->sub_pending[i];
        if (p->sub != NULL && iotc_time_reached(c->now_ms, p->sent_ms + IOTC_ACK_TIMEOUT_MS)) {
            iotc_conn_fail(c, IOTC_REASON_LOST, p->type == IOTC_CMD_UNSUBSCRIBE ? IOTC_DETAIL_UNSUBACK_TIMEOUT : IOTC_DETAIL_SUBACK_TIMEOUT);
            return true;
        }
    }
    return false;
}

/* The keep-alive in ms, as coreMQTT uses it: the server's, if it set a shorter one. */
static uint32_t keep_alive_ms(const iotc_t *c)
{
    uint32_t ka_ms = 1000U * (uint32_t)c->mqtt.keepAliveIntervalSec;

    return ka_ms > PACKET_TX_TIMEOUT_MS ? PACKET_TX_TIMEOUT_MS : ka_ms;
}

/* coreMQTT pings when nothing was sent for the keep-alive. The core also
 * pings when nothing was received for it, so a device that only sends
 * QoS 0 still finds a connection that died silently, within the keep-alive
 * and PINGRESP's limit (CONN-2). coreMQTT's own rule for that has a limit
 * fixed at build time, set out of the way in core_mqtt_config.h. */
static void ping_if_silent(iotc_t *c)
{
    uint32_t ka_ms = keep_alive_ms(c);
    MQTTStatus_t status;

    if (ka_ms == 0U || c->mqtt.waitingForPingResp || c->state != IOTC_CONNECTED ||
        !iotc_time_reached(c->now_ms, c->mqtt.lastPacketRxTime + ka_ms) ||
        iotc_transport_tx_room(&c->net) < IOTC_READ_ROOM) {
        return;
    }
    status = MQTT_Ping(&c->mqtt);
    if (status != MQTTSuccess) {
        iotc_conn_fail_mqtt(c, status);
    }
}

void iotc_module_traffic(const iotc_t *c, iotc_traffic_t *out)
{
    uint32_t tx = c->mqtt.lastPacketTxTime;
    uint32_t rx = c->mqtt.lastPacketRxTime;
    uint32_t first = iotc_time_earlier(tx, rx);

    out->last_ms = first == tx ? rx : tx;
    out->keep_alive_ms = keep_alive_ms(c);
    out->ping_ms = first + out->keep_alive_ms;   /* as iotc_session_deadline() */
}

/* A time over 24.8 days old would look like one ahead (architecture, 4.1).
 * Only a kept publish waits so long: the queue empties while the connection
 * is down. */
void iotc_session_age(iotc_t *c)
{
    for (size_t i = 0; i < IOTC_QOS1_PLACES; i++) {
        iotc_slot_t *s = &c->slots[i];

        if (s->used && (int32_t)(c->now_ms - s->taken_ms) >= DAY_MS && s->waited_days < UINT16_MAX) {
            s->taken_ms += (uint32_t)DAY_MS;
            s->waited_days++;
        }
    }
}

void iotc_session_step(iotc_t *c)
{
    unsigned int n;

    for (n = 0; n < IOTC_RECV_PER_STEP; n++) {
        uint32_t before = c->net.rx_bytes;
        bool pinged = c->mqtt.waitingForPingResp;
        MQTTStatus_t status;

        /* Room for what coreMQTT sends while it reads (core.h). Without
         * it, wait until the socket takes what is queued. */
        if (iotc_transport_tx_room(&c->net) < IOTC_READ_ROOM) {
            break;
        }
        status = MQTT_ProcessLoop(&c->mqtt);
        /* It keeps PINGRESP to itself, and only says so here. */
        if (pinged && !c->mqtt.waitingForPingResp) {
            ping_answered(c);
        }
#if !IOTC_MQTT_V311
        if (status == MQTTRecvFailed && !c->net.failed && iotc_session_drop_too_large(c)) {
            continue;
        }
#endif
        if (status == MQTTKeepAliveTimeout) {
            iotc_conn_fail(c, IOTC_REASON_PING_TIMEOUT, IOTC_DETAIL_PINGRESP);
            return;
        }
        if (status != MQTTSuccess && status != MQTTNeedMoreBytes) {
            iotc_conn_fail_mqtt(c, status);
            return;
        }
        if (c->mqtt.connectStatus != MQTTConnected) {
            iotc_conn_fail(c, IOTC_REASON_SERVER_DISCONNECT, IOTC_DETAIL_DISCONNECT);
            return;
        }
        /* coreMQTT 2.3.1 handles one packet a call, and may leave whole
         * ones in its buffer; 5.0.2 handles all it read. */
        if (status == MQTTNeedMoreBytes || (c->net.rx_bytes == before && c->mqtt.index == 0U)) {
            break;   /* all that has arrived is read */
        }
    }
    /* At the limit (EVT-3), or with data the transport holds: again. */
    if (n == IOTC_RECV_PER_STEP || iotc_transport_rx_pending(&c->net)) {
        c->more_work = true;
    }
    if (acks_overdue(c)) {
        return;
    }
    ping_if_silent(c);
    if (c->state == IOTC_CONNECTED) {
        resend(c);
    }
    if (c->state == IOTC_CONNECTED) {
        resubscribe(c);
    }
}

bool iotc_session_deadline(const iotc_t *c, uint32_t *deadline_ms)
{
    uint32_t ka_ms = keep_alive_ms(c);
    bool have = false;
    uint32_t d = 0;

    if (c->mqtt.waitingForPingResp) {
        d = c->mqtt.pingReqSendTimeMs + MQTT_PINGRESP_TIMEOUT_MS + 1U;   /* coreMQTT: elapsed > limit */
        have = true;
    } else if (ka_ms != 0U) {
        /* Nothing sent, or nothing received, for the keep-alive. */
        d = iotc_time_earlier(c->mqtt.lastPacketTxTime + ka_ms, c->mqtt.lastPacketRxTime + ka_ms);
        have = true;
    }
    for (size_t i = 0; i < IOTC_QOS1_PLACES; i++) {
        if (c->slots[i].used && !c->slots[i].send) {
            uint32_t t = c->slots[i].sent_ms + IOTC_ACK_TIMEOUT_MS;
            d = have ? iotc_time_earlier(d, t) : t;
            have = true;
        }
    }
    for (size_t i = 0; i < IOTC_SUB_IN_FLIGHT; i++) {
        if (c->sub_pending[i].sub != NULL) {
            uint32_t t = c->sub_pending[i].sent_ms + IOTC_ACK_TIMEOUT_MS;
            d = have ? iotc_time_earlier(d, t) : t;
            have = true;
        }
    }
    *deadline_ms = d;
    return have;
}

void iotc_session_lost(iotc_t *c)
{
    bool persistent = !c->cfg.clean_session;

    for (size_t i = 0; i < IOTC_QOS1_PLACES; i++) {
        iotc_slot_t *s = &c->slots[i];
        if (s->used && !persistent) {
            s->used = false;
            iotc_publish_untake(c, 1U);
            emit_published(c, s->id, IOTC_PUB_FAILED, IOTC_FAIL_SESSION_LOST, NULL);
        }
    }
    for (size_t i = 0; i < IOTC_SUB_IN_FLIGHT; i++) {
        iotc_sub_pending_t *p = &c->sub_pending[i];
        iotc_sub_t *s = p->sub;
        if (s == NULL) {
            continue;
        }
        p->sub = NULL;
        switch (p->type) {
        case IOTC_CMD_SUBSCRIBE:
            iotc_subs_remove(c, s);   /* its result unknown: the application may try again */
            emit_sub(c, p->type, s, false, 0, IOTC_FAIL_DISCONNECTED, NULL);
            break;
        case IOTC_CMD_UNSUBSCRIBE:
            /* A clean session is gone, and the subscription with it. A
             * persistent one may still hold it: still subscribed. */
            if (!persistent) {
                iotc_subs_remove(c, s);
            }
            emit_sub(c, p->type, s, !persistent, 0, persistent ? IOTC_FAIL_DISCONNECTED : IOTC_FAIL_NONE, NULL);
            break;
        case IOTC_CMD_PUBLISH:
        case IOTC_CMD_RESUBSCRIBE:
            break;   /* made again with the others */
        }
    }
    c->resub_next = NULL;
    c->resub_active = false;
}

void iotc_session_resume(iotc_t *c, bool session_present)
{
    uint32_t resent = 0;
    uint32_t republished = 0;

    /* Every kept publish goes again. With the session resumed, coreMQTT
     * still has the records of those the server hasn't acknowledged: they
     * go as resends, DUP set, with their packet IDs. The rest, and all of
     * them on a new session, go as new publishes: at least once (MQTT-5). */
    for (size_t i = 0; i < IOTC_QOS1_PLACES; i++) {
        c->slots[i].send = c->slots[i].used;
        c->slots[i].dup = false;
    }
    if (session_present) {
        MQTTStateCursor_t cursor = MQTT_STATE_CURSOR_INITIALIZER;
        uint16_t packet_id;

        while ((packet_id = MQTT_PublishToResend(&c->mqtt, &cursor)) != MQTT_PACKET_ID_INVALID) {
            for (size_t i = 0; i < IOTC_QOS1_PLACES; i++) {
                if (c->slots[i].used && c->slots[i].packet_id == packet_id) {
                    c->slots[i].dup = true;
                }
            }
        }
    }
    for (size_t i = 0; i < IOTC_QOS1_PLACES; i++) {
        resent += c->slots[i].send && c->slots[i].dup ? 1U : 0U;
        republished += c->slots[i].send && !c->slots[i].dup ? 1U : 0U;
    }
    /* The server forgot the subscriptions with the session. */
    c->resub_next = session_present ? NULL : c->subs;
    c->resub_active = c->resub_next != NULL;
    c->resub_ok = 0;
    c->resub_from_ms = c->now_ms;

    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[3] = {
            IOTC_F_BOOL(IOTC_KEY_SESSION_PRESENT, session_present),
            IOTC_F_U32(IOTC_KEY_RESEND, resent),
            IOTC_F_U32(IOTC_KEY_REPUBLISH, republished),
        };

        iotc_log(c, IOTC_LOG_INFO, IOTC_LOG_MQTT_SESSION, f, 3);
    }
}

/* A kept publish that can't go again: its slot and place are freed, and
 * the application told why. A resend's record in coreMQTT, kept with the
 * session, goes too: else its place stays taken for as long as the session
 * lasts, and with as many records as slots, a QoS 1 publish fails for each
 * one left (#7). The server acknowledges only what it receives, so no
 * PUBACK comes for the packet ID freed. */
static void drop_kept(iotc_t *c, iotc_slot_t *s, bool recorded, iotc_pub_result_t result, iotc_fail_t why)
{
    if (recorded) {
        (void)MQTT_CancelCallback(&c->mqtt, s->packet_id);
    }
    s->used = false;
    s->send = false;
    iotc_publish_untake(c, 1U);
    emit_published(c, s->id, result, why, NULL);
}

void iotc_module_give_up(iotc_t *c, uint32_t id)
{
    for (size_t i = 0; i < IOTC_QOS1_PLACES; i++) {
        iotc_slot_t *s = &c->slots[i];

        if (s->used && s->id == id) {
            /* One that waits to go as new, its session lost, has no record:
             * its packet ID may be another's by now. */
            drop_kept(c, s, !s->send || s->dup, IOTC_PUB_FAILED, IOTC_FAIL_DISCONNECTED);
            return;
        }
    }
}

/* The kept publish to send next: the one first sent before the others, as
 * MQTT asks (MQTT-4.6.0-1). A slot's place says nothing of it, as a new
 * publish takes any that is free. While a module holds the gate, only the
 * modules' own: the cloud may have held the device since the application's
 * was sent, and its server would then refuse it, lose it, or close the
 * connection for it (REG-8; architecture, R-16). NULL if there is none. */
static iotc_slot_t *next_to_resend(iotc_t *c)
{
    iotc_slot_t *next = NULL;

    for (size_t i = 0; i < IOTC_QOS1_PLACES; i++) {
        iotc_slot_t *s = &c->slots[i];

        if (s->used && s->send && (s->module || c->gated == 0U) &&
            (next == NULL || (int32_t)(s->order - next->order) < 0)) {
            next = s;
        }
    }
    return next;
}

/* Those that ran out while the connection was down, or since, waiting for
 * the gate: said now, not after a hold that may last for weeks. */
static void drop_expired(iotc_t *c)
{
    for (size_t i = 0; i < IOTC_QOS1_PLACES; i++) {
        iotc_slot_t *s = &c->slots[i];
        uint32_t left_s;

        if (s->used && s->send && !expiry_left(c, &s->msg, s->taken_ms, s->waited_days, &left_s)) {
            drop_kept(c, s, s->dup, IOTC_PUB_EXPIRED, IOTC_FAIL_NONE);
        }
    }
}

/* Send the kept publishes that may go, as room allows. */
static void resend(iotc_t *c)
{
    iotc_slot_t *s;

    drop_expired(c);
    while ((s = next_to_resend(c)) != NULL) {
        MQTTPublishInfo_t info;
        iotc_mqttv_props_t props;
        uint32_t left_s = 0;
        uint32_t size = 0;
        MQTTStatus_t status;

        (void)expiry_left(c, &s->msg, s->taken_ms, s->waited_days, &left_s);
        publish_info(&s->msg, &info);
        info.dup = s->dup;
        // cppcheck-suppress knownConditionTrueFalse ; always succeeds in the MQTT 3.1.1 build
        if (iotc_mqttv_props(&props, s->msg.props, left_s) != MQTTSuccess ||
            iotc_mqttv_publish_size(&info, &props, iotc_mqttv_server_max_packet(&c->mqtt), &size) != MQTTSuccess) {
            /* The new server's limit is lower: it can't go. */
            drop_kept(c, s, s->dup, IOTC_PUB_FAILED, IOTC_FAIL_TOO_LARGE);
            continue;
        }
        if (size > iotc_transport_tx_room(&c->net)) {
            return;
        }
        if (!s->dup) {
            s->packet_id = MQTT_GetPacketId(&c->mqtt);
        }
        status = iotc_mqttv_publish(&c->mqtt, &info, s->packet_id, &props);
        if (status != MQTTSuccess) {
            if (c->net.failed) {
                iotc_conn_fail_mqtt(c, status);
                return;
            }
            /* A new publish's packet ID is new: no other record has it. */
            drop_kept(c, s, true, IOTC_PUB_FAILED, send_refused(c));
            continue;
        }
        s->send = false;
        s->sent_ms = c->now_ms;
    }
}

/* Subscribe again, one subscription at a time, as places allow. */
static void resubscribe(iotc_t *c)
{
    while (c->resub_next != NULL && c->state == IOTC_CONNECTED) {
        iotc_cmd_t cmd;

        memset(&cmd, 0, sizeof(cmd));
        cmd.type = IOTC_CMD_RESUBSCRIBE;
        cmd.u.sub = c->resub_next;
        if (!do_sub(c, &cmd)) {
            return;
        }
        if (cmd.u.sub == c->resub_next) {
            c->resub_next = c->resub_next->next_;
        }
    }
    resubscribed_if_done(c);   /* the last ones may have been removed unsent */
}

/* Every subscription made again has its answer: said once, as until then a
 * message to it was lost (docs/cloud-interop.md, question 10). Refusals
 * are said apart. */
static void resubscribed_if_done(iotc_t *c)
{
    if (!c->resub_active || c->resub_next != NULL) {
        return;
    }
    for (size_t i = 0; i < IOTC_SUB_IN_FLIGHT; i++) {
        if (c->sub_pending[i].sub != NULL && c->sub_pending[i].type == IOTC_CMD_RESUBSCRIBE) {
            return;
        }
    }
    c->resub_active = false;
    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[2] = {
            IOTC_F_U32(IOTC_KEY_SUBS, c->resub_ok),
            IOTC_F_U32(IOTC_KEY_MS, c->now_ms - c->resub_from_ms),
        };

        iotc_log(c, IOTC_LOG_INFO, IOTC_LOG_MQTT_RESUBSCRIBED, f, 2);
    }
}

/* --- The commands -------------------------------------------------------------- */

static void publish_info(const iotc_msg_t *m, MQTTPublishInfo_t *info)
{
    memset(info, 0, sizeof(*info));
    info->qos = m->qos == 1U ? MQTTQoS1 : MQTTQoS0;
    info->retain = m->retain;
    info->pTopicName = m->topic;
    info->topicNameLength = m->topic_len;
    info->pPayload = m->payload;
    info->payloadLength = m->payload_len;
}

bool iotc_publish_fits(const iotc_t *c, const iotc_msg_t *m)
{
    MQTTPublishInfo_t info;
    iotc_mqttv_props_t props;
    uint32_t size = 0;
    uint32_t max = IOTC_TX_QUEUE;

#if IOTC_MQTT_V311
    (void)c;   /* the server's limit is MQTT's */
#else
    if (c->state == IOTC_CONNECTED && iotc_mqttv_server_max_packet(&c->mqtt) < max) {
        max = iotc_mqttv_server_max_packet(&c->mqtt);
    }
#endif
    publish_info(m, &info);
    // cppcheck-suppress knownConditionTrueFalse ; always succeeds in the MQTT 3.1.1 build
    return iotc_mqttv_props(&props, m->props, m->props != NULL ? m->props->expiry_s : 0U) == MQTTSuccess &&
           iotc_mqttv_publish_size(&info, &props, max, &size) == MQTTSuccess;
}

bool iotc_publish_over_server(const iotc_t *c, const iotc_msg_t *m)
{
#if IOTC_MQTT_V311
    (void)c;
    (void)m;
    return false;   /* the server's limit is MQTT's */
#else
    MQTTPublishInfo_t info;
    iotc_mqttv_props_t props;
    uint32_t size = 0;

    if (c->state != IOTC_CONNECTED) {
        return false;
    }
    publish_info(m, &info);
    return iotc_mqttv_props(&props, m->props, m->props != NULL ? m->props->expiry_s : 0U) == MQTTSuccess &&
           iotc_mqttv_publish_size(&info, &props, IOTC_TX_QUEUE, &size) == MQTTSuccess &&
           size > iotc_mqttv_server_max_packet(&c->mqtt);
#endif
}

/* After coreMQTT failed to send: if the transport failed, so did the
 * connection. */
static void send_failed(iotc_t *c, MQTTStatus_t status)
{
    if (c->net.failed) {
        iotc_conn_fail_mqtt(c, status);
    }
}

static uint16_t in_flight(const iotc_t *c)
{
    uint16_t n = 0;
    for (size_t i = 0; i < IOTC_QOS1_PLACES; i++) {
        n = (uint16_t)(n + (c->slots[i].used ? 1U : 0U));
    }
    return n;
}

/* Each returns false when it must wait: for room in the send queue, or for
 * an acknowledgement to free a place. */
bool iotc_session_publish(iotc_t *c, const iotc_cmd_t *cmd, bool module)
{
    const iotc_msg_t *m = &cmd->u.msg;
    MQTTPublishInfo_t info;
    iotc_mqttv_props_t props;
    uint32_t left_s = 0;
    uint32_t size = 0;
    iotc_slot_t *slot = NULL;
    uint16_t packet_id = 0;
    MQTTStatus_t status;

    if (!expiry_left(c, m, cmd->taken_ms, 0, &left_s)) {
        if (m->qos == 1U) {
            iotc_publish_untake(c, 1U);
        }
        emit_published(c, cmd->id, IOTC_PUB_EXPIRED, IOTC_FAIL_NONE, NULL);   /* waited in the queue too long */
        return true;
    }
    publish_info(m, &info);
    // cppcheck-suppress knownConditionTrueFalse ; always succeeds in the MQTT 3.1.1 build
    if (c->state != IOTC_CONNECTED || iotc_mqttv_props(&props, m->props, left_s) != MQTTSuccess ||
        iotc_mqttv_publish_size(&info, &props, iotc_mqttv_server_max_packet(&c->mqtt), &size) != MQTTSuccess ||
        size > IOTC_TX_QUEUE) {
        if (m->qos == 1U) {
            iotc_publish_untake(c, 1U);
        }
        emit_published(c, cmd->id, IOTC_PUB_FAILED,
                       c->state != IOTC_CONNECTED ? IOTC_FAIL_DISCONNECTED : IOTC_FAIL_TOO_LARGE, NULL);
        return true;
    }
    if (size > iotc_transport_tx_room(&c->net)) {
        return false;
    }
    if (m->qos == 1U) {
        /* Not before those that go again: the receiver would take the
         * older message for the latest. */
        if (next_to_resend(c) != NULL) {
            return false;
        }
        /* The server's Receive Maximum (MQTT 5) may allow fewer than the
         * slots. Those that wait for the gate count too: they have their
         * records in coreMQTT, which allows as many as the server. A slot
         * is always free: the reservation saw to it. */
        if (in_flight(c) >= iotc_mqttv_server_receive_max(&c->mqtt)) {
            return false;
        }
        for (size_t i = 0; i < IOTC_QOS1_PLACES && slot == NULL; i++) {
            slot = c->slots[i].used ? NULL : &c->slots[i];
        }
        if (slot == NULL) {
            return false;
        }
        packet_id = MQTT_GetPacketId(&c->mqtt);
    }
    status = iotc_mqttv_publish(&c->mqtt, &info, packet_id, &props);
    if (status != MQTTSuccess) {
        if (m->qos == 1U) {
            iotc_publish_untake(c, 1U);
        }
        emit_published(c, cmd->id, IOTC_PUB_FAILED, send_refused(c), NULL);
        send_failed(c, status);
        return true;
    }
    if (slot != NULL) {
        slot->used = true;
        slot->module = module;
        slot->order = c->next_order++;
        slot->packet_id = packet_id;
        slot->id = cmd->id;
        slot->sent_ms = c->now_ms;
        slot->taken_ms = cmd->taken_ms;
        slot->waited_days = 0;
        slot->msg = *m;
    } else {
        emit_published(c, cmd->id, IOTC_PUB_SENT, IOTC_FAIL_NONE, NULL);
    }
    return true;
}

static bool do_sub(iotc_t *c, const iotc_cmd_t *cmd)
{
    iotc_sub_t *s = cmd->u.sub;
    iotc_sub_pending_t *pending = NULL;
    MQTTSubscribeInfo_t info;
    uint32_t size = 0;
    MQTTStatus_t status;
    bool subscribe = cmd->type != IOTC_CMD_UNSUBSCRIBE;

    memset(&info, 0, sizeof(info));
    info.qos = s->qos == 1U ? MQTTQoS1 : MQTTQoS0;
    info.pTopicFilter = s->filter;
    info.topicFilterLength = (uint16_t)strlen(s->filter);   /* checked: on_publish() */
    iotc_mqttv_sub_retain(&info, s);
    status = iotc_mqttv_sub_size(&info, subscribe, iotc_mqttv_server_max_packet(&c->mqtt), &size);
    if (c->state != IOTC_CONNECTED || status != MQTTSuccess || size > IOTC_TX_QUEUE) {
        if (cmd->type != IOTC_CMD_SUBSCRIBE) {
            iotc_subs_remove(c, s);   /* unsubscribed, or no longer subscribed */
        }
        emit_sub(c, cmd->type, s, false, 0, c->state != IOTC_CONNECTED ? IOTC_FAIL_DISCONNECTED : IOTC_FAIL_TOO_LARGE,
                 NULL);
        return true;
    }
    for (size_t i = 0; i < IOTC_SUB_IN_FLIGHT && pending == NULL; i++) {
        pending = c->sub_pending[i].sub == NULL ? &c->sub_pending[i] : NULL;
    }
    if (pending == NULL || size > iotc_transport_tx_room(&c->net)) {
        return false;
    }
    pending->packet_id = MQTT_GetPacketId(&c->mqtt);
    if (cmd->type == IOTC_CMD_SUBSCRIBE) {
        iotc_subs_append(c, s);   /* a message may come before SUBACK */
    }
    status = iotc_mqttv_subscribe(&c->mqtt, &info, subscribe, pending->packet_id);
    if (status != MQTTSuccess) {
        iotc_subs_remove(c, s);
        emit_sub(c, cmd->type, s, false, 0, send_refused(c), NULL);
        send_failed(c, status);
        return true;
    }
    pending->sub = s;
    pending->type = cmd->type;
    pending->sent_ms = c->now_ms;
    return true;
}

/* The application's publish, unless a module holds the gate: then it
 * fails when its turn comes, so nothing queued before slips through. */
static bool publish_or_gated(iotc_t *c, const iotc_cmd_t *cmd)
{
    if (c->gated != 0U) {
        if (cmd->u.msg.qos == 1U) {
            iotc_publish_untake(c, 1U);
        }
        emit_published(c, cmd->id, IOTC_PUB_FAILED, IOTC_FAIL_GATED, NULL);
        return true;
    }
    return iotc_session_publish(c, cmd, false);
}

void iotc_session_commands(iotc_t *c)
{
    iotc_cmd_t cmd;

    /* At most a queue's worth per step (EVT-3): commands queued by the
     * callbacks they lead to wait for the next step. */
    for (unsigned int n = 0; n < IOTC_COMMAND_QUEUE_LEN && iotc_queue_peek(c, &cmd); n++) {
        bool done = cmd.type == IOTC_CMD_PUBLISH ? publish_or_gated(c, &cmd) : do_sub(c, &cmd);
        if (!done) {
            return;
        }
        iotc_queue_pop(c);
    }
}
