/*
 * The connected state's work (api-design.md, section 12, step 3b): what
 * arrives, through coreMQTT's MQTT_ProcessLoop(), and the commands from
 * the queue: publishes at QoS 0 and 1, subscribes and unsubscribes. Also
 * the keep-alive's deadlines, the acknowledgements' time limits (CONN-4),
 * and dropping a packet too large for the buffer (MQTT-8).
 *
 * Still to come (3c): sending QoS 1 publishes again and subscribing again
 * after a reconnect, and the refused delay (CONN-9). Until then, a lost
 * connection fails whatever is in flight.
 */
#include <string.h>

#include "core.h"
#include "core_mqtt_config_defaults.h"   /* the keep-alive's times */
#include "iotc_time.h"
#include "transport.h"

/* The client around coreMQTT's context. */
static iotc_t *client_of(MQTTContext_t *ctx)
{
    return (iotc_t *)((char *)ctx - offsetof(iotc_t, mqtt));
}

static void qos1_release(iotc_t *c)
{
    pal_lock(c->pal);
    if (c->qos1_reserved != 0U) {
        c->qos1_reserved--;
    }
    pal_unlock(c->pal);
}

static void emit_published(iotc_t *c, uint32_t id, iotc_pub_result_t result, const iotc_server_reason_t *server)
{
    iotc_event_t e;

    memset(&e, 0, sizeof(e));
    e.type = IOTC_EV_PUBLISHED;
    e.u.published.id = id;
    e.u.published.result = result;
    if (server != NULL) {
        e.u.published.server = *server;
    }
    iotc_emit(c, &e);
}

static void emit_sub(iotc_t *c, iotc_cmd_type_t type, iotc_sub_t *s, bool ok, uint8_t granted,
                     const iotc_server_reason_t *server)
{
    iotc_event_t e;

    memset(&e, 0, sizeof(e));
    e.type = type == IOTC_CMD_SUBSCRIBE ? IOTC_EV_SUBSCRIBED : IOTC_EV_UNSUBSCRIBED;
    e.u.subscription.sub = s;
    e.u.subscription.ok = ok;
    e.u.subscription.granted_qos = granted;
    if (server != NULL) {
        e.u.subscription.server = *server;
    }
    iotc_emit(c, &e);
}

/* --- What arrives ---------------------------------------------------------------- */

/* The server's reason code and Reason String (MQTT-1).
 *
 * Workaround for coreMQTT 5.0.2 (docs/upstream-issues.md, UP-3): for an
 * incoming acknowledgement or DISCONNECT, the property buffer's end
 * (currentIndex) is left at 0, so the getters would see no properties. A
 * copy with its end set is read instead. */
static void server_reason(const MQTTDeserializedInfo_t *info, const MQTTPropBuilder_t *props,
                          iotc_server_reason_t *out)
{
    MQTTPropBuilder_t p;
    size_t index = 0;
    uint8_t type;

    memset(out, 0, sizeof(*out));
    if (info->pReasonCode != NULL && info->pReasonCode->reasonCode != NULL &&
        info->pReasonCode->reasonCodeLength > 0U) {
        out->code = info->pReasonCode->reasonCode[0];
    }
    if (props == NULL || props->pBuffer == NULL) {
        return;
    }
    p = *props;
    if (p.currentIndex == 0U) {
        p.currentIndex = p.bufferLength;
    }
    while (MQTT_GetNextPropertyType(&p, &index, &type) == MQTTSuccess) {
        if (type == MQTT_REASON_STRING_ID) {
            const char *text = NULL;
            size_t len = 0;
            if (MQTTPropGet_ReasonString(&p, &index, &text, &len) == MQTTSuccess) {
                out->string = text;
                out->string_len = (uint16_t)(len > UINT16_MAX ? UINT16_MAX : len);
            }
            return;
        }
        if (MQTT_SkipNextProperty(&p, &index) != MQTTSuccess) {
            return;
        }
    }
}

/* To the first subscription whose filter matches (api-design.md, 4.3). */
static void on_publish(iotc_t *c, const MQTTPublishInfo_t *p)
{
    iotc_log_field_t f[1];

    c->stats.received++;
    for (iotc_sub_t *s = c->subs; s != NULL; s = s->next_) {
        bool match = false;
        if (MQTT_MatchTopic(p->pTopicName, p->topicNameLength, s->filter, strlen(s->filter), &match) ==
                MQTTSuccess &&
            match) {
            iotc_rx_msg_t m;
            m.topic = (const uint8_t *)p->pTopicName;
            m.topic_len = (uint16_t)p->topicNameLength;
            m.payload = (const uint8_t *)p->pPayload;
            m.payload_len = p->payloadLength;
            m.qos = (uint8_t)p->qos;
            m.retain = p->retain;
            m.dup = p->dup;
            s->on_message(s->ctx, &m);
            return;
        }
    }
    f[0] = iotc_field_u32("topic_len", (uint32_t)p->topicNameLength);
    iotc_log(c, IOTC_LOG_WARN, "mqtt.unmatched", f, 1);
}

static void on_puback(iotc_t *c, uint16_t packet_id, const iotc_server_reason_t *server)
{
    for (size_t i = 0; i < IOTC_QOS1_SLOTS; i++) {
        iotc_slot_t *s = &c->slots[i];
        if (s->used && s->packet_id == packet_id) {
            uint32_t id = s->id;
            bool ok = server->code < 0x80U;
            s->used = false;
            qos1_release(c);
            if (ok) {
                c->stats.published++;
            }
            emit_published(c, id, ok ? IOTC_PUB_ACKNOWLEDGED : IOTC_PUB_REFUSED, server);
            return;
        }
    }
}

static void on_sub_ack(iotc_t *c, iotc_cmd_type_t type, uint16_t packet_id, const iotc_server_reason_t *server)
{
    for (size_t i = 0; i < IOTC_SUB_IN_FLIGHT; i++) {
        iotc_sub_pending_t *p = &c->sub_pending[i];
        if (p->sub != NULL && p->type == type && p->packet_id == packet_id) {
            iotc_sub_t *s = p->sub;
            bool ok = server->code < 0x80U;
            p->sub = NULL;
            if (!ok || type == IOTC_CMD_UNSUBSCRIBE) {
                iotc_subs_remove(c, s);
            }
            emit_sub(c, type, s, ok, ok && type == IOTC_CMD_SUBSCRIBE ? server->code : 0U, server);
            return;
        }
    }
}

/* coreMQTT's callback, inside MQTT_ProcessLoop(). The application's
 * callbacks it leads to may only queue commands, never call coreMQTT.
 * Its parameters are MQTTEventCallback_t's, so they can't be const. */
// cppcheck-suppress-begin constParameterPointer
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
            on_publish(c, info->pPublishInfo);
        }
        return true;
    }
    server_reason(info, props, &server);
    switch (type) {
    case MQTT_PACKET_TYPE_PUBACK:
        on_puback(c, info->packetIdentifier, &server);
        break;
    case MQTT_PACKET_TYPE_SUBACK:
        on_sub_ack(c, IOTC_CMD_SUBSCRIBE, info->packetIdentifier, &server);
        break;
    case MQTT_PACKET_TYPE_UNSUBACK:
        on_sub_ack(c, IOTC_CMD_UNSUBSCRIBE, info->packetIdentifier, &server);
        break;
    default:
        break;   /* PINGRESP; DISCONNECT is seen from coreMQTT's state */
    }
    return true;
}
// cppcheck-suppress-end constParameterPointer

/* MQTT_ProcessLoop() failed to read: if the packet in coreMQTT's buffer is
 * larger than the buffer, drop it and go on (MQTT-8). coreMQTT 5.0.2 would
 * end the connection. */
static bool drop_too_large(iotc_t *c)
{
    const uint8_t *b = c->buffer;
    size_t have = c->mqtt.index;
    uint32_t remaining = 0;
    uint32_t multiplier = 1;
    size_t i;
    uint32_t total;
    iotc_event_t e;
    iotc_log_field_t f[1];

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
    c->mqtt.index = 0;
    c->stats.dropped++;

    f[0] = iotc_field_u32("bytes", total);
    iotc_log(c, IOTC_LOG_WARN, "mqtt.dropped", f, 1);
    memset(&e, 0, sizeof(e));
    e.type = IOTC_EV_DROPPED;
    e.u.dropped.packet_len = total;
    iotc_emit(c, &e);
    return true;
}

static bool acks_overdue(iotc_t *c)
{
    for (size_t i = 0; i < IOTC_QOS1_SLOTS; i++) {
        if (c->slots[i].used && iotc_time_reached(c->now_ms, c->slots[i].sent_ms + IOTC_ACK_TIMEOUT_MS)) {
            iotc_conn_fail(c, IOTC_REASON_LOST, "puback_timeout");
            return true;
        }
    }
    for (size_t i = 0; i < IOTC_SUB_IN_FLIGHT; i++) {
        const iotc_sub_pending_t *p = &c->sub_pending[i];
        if (p->sub != NULL && iotc_time_reached(c->now_ms, p->sent_ms + IOTC_ACK_TIMEOUT_MS)) {
            iotc_conn_fail(c, IOTC_REASON_LOST, p->type == IOTC_CMD_SUBSCRIBE ? "suback_timeout" : "unsuback_timeout");
            return true;
        }
    }
    return false;
}

/* The keep-alive in ms, as coreMQTT uses it: the server's, if it set one. */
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
        iotc_conn_fail(c, IOTC_REASON_LOST, MQTT_Status_strerror(status));
    }
}

void iotc_session_step(iotc_t *c)
{
    unsigned int n;

    for (n = 0; n < IOTC_RECV_PER_STEP; n++) {
        uint32_t before = c->net.rx_bytes;
        MQTTStatus_t status;

        /* Room for what coreMQTT sends while it reads (core.h). Without
         * it, wait until the socket takes what is queued. */
        if (iotc_transport_tx_room(&c->net) < IOTC_READ_ROOM) {
            break;
        }
        status = MQTT_ProcessLoop(&c->mqtt);
        if (status == MQTTRecvFailed && !c->net.failed && drop_too_large(c)) {
            continue;
        }
        if (status == MQTTKeepAliveTimeout) {
            iotc_conn_fail(c, IOTC_REASON_PING_TIMEOUT, "pingresp");
            return;
        }
        if (status != MQTTSuccess && status != MQTTNeedMoreBytes) {
            iotc_conn_fail(c, IOTC_REASON_LOST, MQTT_Status_strerror(status));
            return;
        }
        if (c->mqtt.connectStatus != MQTTConnected) {
            iotc_conn_fail(c, IOTC_REASON_SERVER_DISCONNECT, "disconnect");
            return;
        }
        if (status == MQTTNeedMoreBytes || c->net.rx_bytes == before) {
            break;   /* all that has arrived is read */
        }
    }
    /* At the limit (EVT-3), or with data the transport holds: again. */
    if (n == IOTC_RECV_PER_STEP || iotc_transport_rx_pending(&c->net)) {
        c->more_work = true;
    }
    if (!acks_overdue(c)) {
        ping_if_silent(c);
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
    for (size_t i = 0; i < IOTC_QOS1_SLOTS; i++) {
        if (c->slots[i].used) {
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
    for (size_t i = 0; i < IOTC_QOS1_SLOTS; i++) {
        iotc_slot_t *s = &c->slots[i];
        if (s->used) {
            s->used = false;
            qos1_release(c);
            emit_published(c, s->id, IOTC_PUB_FAILED, NULL);
        }
    }
    for (size_t i = 0; i < IOTC_SUB_IN_FLIGHT; i++) {
        iotc_sub_pending_t *p = &c->sub_pending[i];
        if (p->sub != NULL) {
            iotc_sub_t *s = p->sub;
            p->sub = NULL;
            iotc_subs_remove(c, s);
            emit_sub(c, p->type, s, false, 0, NULL);
        }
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
    uint32_t remaining = 0;
    uint32_t size = 0;
    uint32_t max = IOTC_TX_QUEUE;

    if (c->state == IOTC_CONNECTED && c->mqtt.connectionProperties.serverMaxPacketSize < max) {
        max = c->mqtt.connectionProperties.serverMaxPacketSize;
    }
    publish_info(m, &info);
    return MQTT_GetPublishPacketSize(&info, NULL, &remaining, &size, max) == MQTTSuccess;
}

/* After coreMQTT failed to send: if the transport failed, so did the
 * connection. */
static void send_failed(iotc_t *c, MQTTStatus_t status)
{
    if (c->net.failed) {
        iotc_conn_fail(c, IOTC_REASON_LOST, MQTT_Status_strerror(status));
    }
}

static uint16_t in_flight(const iotc_t *c)
{
    uint16_t n = 0;
    for (size_t i = 0; i < IOTC_QOS1_SLOTS; i++) {
        n = (uint16_t)(n + (c->slots[i].used ? 1U : 0U));
    }
    return n;
}

/* Each returns false when it must wait: for room in the send queue, or for
 * an acknowledgement to free a place. */
static bool do_publish(iotc_t *c, const iotc_cmd_t *cmd)
{
    const iotc_msg_t *m = &cmd->u.msg;
    MQTTPublishInfo_t info;
    uint32_t remaining = 0;
    uint32_t size = 0;
    iotc_slot_t *slot = NULL;
    uint16_t packet_id = 0;
    MQTTStatus_t status;

    publish_info(m, &info);
    if (c->state != IOTC_CONNECTED ||
        MQTT_GetPublishPacketSize(&info, NULL, &remaining, &size,
                                  c->mqtt.connectionProperties.serverMaxPacketSize) != MQTTSuccess ||
        size > IOTC_TX_QUEUE) {
        if (m->qos == 1U) {
            qos1_release(c);
        }
        emit_published(c, cmd->id, IOTC_PUB_FAILED, NULL);
        return true;
    }
    if (size > iotc_transport_tx_room(&c->net)) {
        return false;
    }
    if (m->qos == 1U) {
        /* The server's Receive Maximum (MQTT 5) may allow fewer than the
         * slots. A slot is always free: the reservation saw to it. */
        if (in_flight(c) >= c->mqtt.connectionProperties.serverReceiveMax) {
            return false;
        }
        for (size_t i = 0; i < IOTC_QOS1_SLOTS && slot == NULL; i++) {
            slot = c->slots[i].used ? NULL : &c->slots[i];
        }
        if (slot == NULL) {
            return false;
        }
        packet_id = MQTT_GetPacketId(&c->mqtt);
    }
    status = MQTT_Publish(&c->mqtt, &info, packet_id, NULL);
    if (status != MQTTSuccess) {
        if (m->qos == 1U) {
            qos1_release(c);
        }
        emit_published(c, cmd->id, IOTC_PUB_FAILED, NULL);
        send_failed(c, status);
        return true;
    }
    if (slot != NULL) {
        slot->used = true;
        slot->packet_id = packet_id;
        slot->id = cmd->id;
        slot->sent_ms = c->now_ms;
        slot->msg = *m;
    } else {
        c->stats.published++;
        emit_published(c, cmd->id, IOTC_PUB_SENT, NULL);
    }
    return true;
}

static bool do_sub(iotc_t *c, const iotc_cmd_t *cmd)
{
    iotc_sub_t *s = cmd->u.sub;
    iotc_sub_pending_t *pending = NULL;
    MQTTSubscribeInfo_t info;
    uint32_t remaining = 0;
    uint32_t size = 0;
    MQTTStatus_t status;
    bool subscribe = cmd->type == IOTC_CMD_SUBSCRIBE;

    memset(&info, 0, sizeof(info));
    info.qos = s->qos == 1U ? MQTTQoS1 : MQTTQoS0;
    info.pTopicFilter = s->filter;
    info.topicFilterLength = strlen(s->filter);
    status = subscribe ? MQTT_GetSubscribePacketSize(&info, 1, NULL, &remaining, &size,
                                                     c->mqtt.connectionProperties.serverMaxPacketSize)
                       : MQTT_GetUnsubscribePacketSize(&info, 1, NULL, &remaining, &size,
                                                       c->mqtt.connectionProperties.serverMaxPacketSize);
    if (c->state != IOTC_CONNECTED || status != MQTTSuccess || size > IOTC_TX_QUEUE) {
        if (!subscribe) {
            iotc_subs_remove(c, s);
        }
        emit_sub(c, cmd->type, s, false, 0, NULL);
        return true;
    }
    for (size_t i = 0; i < IOTC_SUB_IN_FLIGHT && pending == NULL; i++) {
        pending = c->sub_pending[i].sub == NULL ? &c->sub_pending[i] : NULL;
    }
    if (pending == NULL || size > iotc_transport_tx_room(&c->net)) {
        return false;
    }
    pending->packet_id = MQTT_GetPacketId(&c->mqtt);
    if (subscribe) {
        iotc_subs_append(c, s);   /* a message may come before SUBACK */
        status = MQTT_Subscribe(&c->mqtt, &info, 1, pending->packet_id, NULL);
    } else {
        status = MQTT_Unsubscribe(&c->mqtt, &info, 1, pending->packet_id, NULL);
    }
    if (status != MQTTSuccess) {
        iotc_subs_remove(c, s);
        emit_sub(c, cmd->type, s, false, 0, NULL);
        send_failed(c, status);
        return true;
    }
    pending->sub = s;
    pending->type = cmd->type;
    pending->sent_ms = c->now_ms;
    return true;
}

void iotc_session_commands(iotc_t *c)
{
    iotc_cmd_t cmd;

    /* At most a queue's worth per step (EVT-3): commands queued by the
     * callbacks they lead to wait for the next step. */
    for (unsigned int n = 0; n < IOTC_COMMAND_QUEUE_LEN && iotc_queue_peek(c, &cmd); n++) {
        bool done = cmd.type == IOTC_CMD_PUBLISH ? do_publish(c, &cmd) : do_sub(c, &cmd);
        if (!done) {
            return;
        }
        iotc_queue_pop(c);
    }
}
