/*
 * The forwarder's local leg on coreMQTT's codec (local_leg.h).
 *
 * coreMQTT encodes CONNECT, SUBSCRIBE, PUBLISH and the acknowledgements,
 * finds each packet's length, and decodes CONNACK, SUBACK, PUBACK and
 * PUBLISH, with the checks it is fuzzed and proved for. What is ours is the
 * order of things: which packet is allowed when, Receive Maximum both
 * ways, keep-alive, packet IDs, and when to acknowledge.
 */
#include <string.h>

#include "core_mqtt_serializer.h"
#include "local_leg.h"

#define SUB_ID 1U   /* the one SUBSCRIBE's; new IDs skip it */

/* MQTT 5, 3.1.2.11.4: the largest a packet can be. */
#define MQTT_MAX_PACKET 268435460U

static bool cfg_ok(const iotc_leg_config_t *c)
{
    return c->client_id != NULL && c->filter != NULL && c->receive_max != 0U && c->out_max != 0U &&
           c->rx != NULL && c->tx != NULL && c->out_ids != NULL && c->rx_size >= 64U &&
           c->rx_size <= MQTT_MAX_PACKET && c->tx_size >= IOTC_LEG_TX_SPARE;
}

iotc_leg_status_t iotc_leg_init(iotc_leg_t *l, const iotc_leg_config_t *cfg)
{
    memset(l, 0, sizeof(*l));
    if (cfg == NULL || !cfg_ok(cfg)) {
        return IOTC_LEG_ARG;
    }
    l->cfg = *cfg;
    l->next_id = SUB_ID + 1U;
    return IOTC_LEG_OK;
}

/* What we told the broker in CONNECT, for coreMQTT's decoders. */
static void our_properties(const iotc_leg_t *l, MQTTConnectionProperties_t *p)
{
    (void)MQTT_InitConnect(p);
    p->receiveMax = l->cfg.receive_max;
    p->maxPacketSize = (uint32_t)l->cfg.rx_size;
    p->sessionExpiry = l->cfg.session_expiry_s;
}

static MQTTFixedBuffer_t tx_room(iotc_leg_t *l)
{
    MQTTFixedBuffer_t room;

    room.pBuffer = &l->cfg.tx[l->tx_len];
    room.size = l->cfg.tx_size - l->tx_len;
    return room;
}

static void queued(iotc_leg_t *l, size_t n, uint32_t now_ms)
{
    l->tx_len += n;
    l->last_tx_ms = now_ms;
}

static iotc_leg_status_t end(iotc_leg_t *l, iotc_fwd_local_why_t why)
{
    iotc_leg_close(l, why);
    return IOTC_LEG_ENDED;
}

static bool ready(const iotc_leg_t *l)
{
    return l->state == IOTC_FWD_LOCAL_READY;
}

/* Up messages flow from CONNACK on, while subscribing too. */
static bool connected(const iotc_leg_t *l)
{
    return l->state == IOTC_FWD_LOCAL_SUBSCRIBING || l->state == IOTC_FWD_LOCAL_READY;
}

static void server_defaults(iotc_leg_t *l)
{
    l->server.max_packet = MQTT_MAX_PACKET;
    l->server.receive_max = UINT16_MAX;
    l->server.keep_alive_s = l->cfg.keep_alive_s;
    l->server.max_qos = 2U;
    l->server.retain = true;
}

iotc_leg_status_t iotc_leg_open(iotc_leg_t *l, uint32_t now_ms)
{
    MQTTConnectInfo_t info;
    uint8_t buf[32];
    MQTTPropBuilder_t props;
    MQTTFixedBuffer_t room;
    uint32_t remaining = 0;
    uint32_t size = 0;

    if (l->state != IOTC_FWD_LOCAL_IDLE || l->cfg.client_id == NULL) {
        return IOTC_LEG_ARG;
    }
    memset(&info, 0, sizeof(info));
    info.cleanSession = false;   /* Clean Start 0: resume the session */
    info.keepAliveSeconds = l->cfg.keep_alive_s;
    info.pClientIdentifier = l->cfg.client_id;
    info.clientIdentifierLength = (uint16_t)strlen(l->cfg.client_id);
    if (l->cfg.username != NULL) {
        info.pUserName = l->cfg.username;
        info.userNameLength = (uint16_t)strlen(l->cfg.username);
    }
    if (l->cfg.password != NULL) {
        info.pPassword = l->cfg.password;
        info.passwordLength = (uint16_t)strlen(l->cfg.password);
    }
    l->rx_len = 0;
    l->tx_len = 0;
    l->unacked = 0;
    l->n_sent = 0;
    l->ping_out = false;
    l->why = IOTC_FWD_LOCAL_WHY_NONE;
    server_defaults(l);
    if (MQTTPropertyBuilder_Init(&props, buf, sizeof(buf)) != MQTTSuccess ||
        MQTTPropAdd_SessionExpiry(&props, l->cfg.session_expiry_s, NULL) != MQTTSuccess ||
        MQTTPropAdd_ReceiveMax(&props, l->cfg.receive_max, NULL) != MQTTSuccess ||
        MQTTPropAdd_MaxPacketSize(&props, (uint32_t)l->cfg.rx_size, NULL) != MQTTSuccess ||
        MQTT_GetConnectPacketSize(&info, NULL, &props, NULL, &remaining, &size) != MQTTSuccess) {
        return IOTC_LEG_ARG;
    }
    room = tx_room(l);
    if (size > room.size || MQTT_SerializeConnect(&info, NULL, &props, NULL, remaining, &room) != MQTTSuccess) {
        return IOTC_LEG_ARG;   /* a client ID or credentials too long for the send buffer's spare */
    }
    l->state = IOTC_FWD_LOCAL_CONNECTING;
    l->opened_ms = now_ms;
    queued(l, size, now_ms);
    return IOTC_LEG_OK;
}

static iotc_leg_status_t subscribe(iotc_leg_t *l, uint32_t now_ms)
{
    MQTTSubscribeInfo_t sub;
    MQTTFixedBuffer_t room = tx_room(l);
    uint32_t remaining = 0;
    uint32_t size = 0;

    memset(&sub, 0, sizeof(sub));
    sub.qos = MQTTQoS1;
    sub.pTopicFilter = l->cfg.filter;
    sub.topicFilterLength = strlen(l->cfg.filter);
    sub.retainAsPublishedOption = true;                 /* the rule decides on the flag (FWD-12) */
    sub.retainHandlingOption = retainSendOnSubIfNotPresent;   /* no old messages again (FWD-12) */
    if (MQTT_GetSubscribePacketSize(&sub, 1, NULL, &remaining, &size, l->server.max_packet) != MQTTSuccess ||
        size > room.size || MQTT_SerializeSubscribe(&sub, 1, NULL, SUB_ID, remaining, &room) != MQTTSuccess) {
        return end(l, IOTC_FWD_LOCAL_WHY_TOO_LARGE);
    }
    l->state = IOTC_FWD_LOCAL_SUBSCRIBING;
    l->opened_ms = now_ms;   /* the SUBACK's deadline */
    queued(l, size, now_ms);
    return IOTC_LEG_OK;
}

static iotc_leg_status_t on_connack(iotc_leg_t *l, const MQTTPacketInfo_t *p, uint32_t now_ms)
{
    MQTTConnectionProperties_t props;
    bool session_present = false;
    MQTTStatus_t s;

    our_properties(l, &props);
    s = MQTT_DeserializeConnAck(p, &session_present, NULL, &props);
    if (s == MQTTServerRefused) {
        return end(l, IOTC_FWD_LOCAL_WHY_REFUSED);
    }
    if (s != MQTTSuccess) {
        return end(l, IOTC_FWD_LOCAL_WHY_PROTOCOL);
    }
    l->server.max_packet = props.serverMaxPacketSize;
    l->server.receive_max = props.serverReceiveMax;
    l->server.max_qos = props.serverMaxQos;
    l->server.retain = props.retainAvailable != 0U;
    /* A longer one, or 0, which is none, would find a dead connection later
     * than ours. coreMQTT's "none set" is UINT16_MAX: never shorter. */
    if (props.serverKeepAlive != 0U && props.serverKeepAlive < l->server.keep_alive_s) {
        l->server.keep_alive_s = props.serverKeepAlive;
    }
    if (!session_present) {
        l->n_out = 0;   /* a new session: no down publish in flight */
    }
    /* Before anything that may end the connection: the broker has forgotten
     * or kept the session either way. */
    if (l->cfg.on_session != NULL) {
        l->cfg.on_session(l->cfg.ctx, session_present);
    }
    if (l->server.max_qos == 0U) {
        return end(l, IOTC_FWD_LOCAL_WHY_LIMITS);   /* neither direction could be QoS 1 */
    }
    if (!session_present) {
        return subscribe(l, now_ms);   /* no subscription either (PoC-3, finding 8) */
    }
    l->state = IOTC_FWD_LOCAL_READY;
    return IOTC_LEG_OK;
}

static iotc_leg_status_t on_suback(iotc_leg_t *l, const MQTTPacketInfo_t *p)
{
    MQTTConnectionProperties_t props;
    MQTTReasonCodeInfo_t reasons;
    uint16_t id = 0;
    MQTTStatus_t s;

    memset(&reasons, 0, sizeof(reasons));
    our_properties(l, &props);
    s = MQTT_DeserializeAck(p, &id, &reasons, NULL, &props);
    if (s == MQTTServerRefused ||
        (s == MQTTSuccess && reasons.reasonCodeLength == 1U && reasons.reasonCode[0] >= 0x80U)) {
        return end(l, IOTC_FWD_LOCAL_WHY_REFUSED);
    }
    if (s != MQTTSuccess || id != SUB_ID || reasons.reasonCodeLength != 1U) {
        return end(l, IOTC_FWD_LOCAL_WHY_PROTOCOL);
    }
    l->state = IOTC_FWD_LOCAL_READY;
    return IOTC_LEG_OK;
}

static iotc_leg_status_t on_puback(iotc_leg_t *l, const MQTTPacketInfo_t *p)
{
    MQTTConnectionProperties_t props;
    MQTTReasonCodeInfo_t reasons;
    uint16_t id = 0;
    uint16_t i = 0;
    uint8_t reason;
    MQTTStatus_t s;

    memset(&reasons, 0, sizeof(reasons));
    our_properties(l, &props);
    s = MQTT_DeserializeAck(p, &id, &reasons, NULL, &props);
    if (s != MQTTSuccess && s != MQTTServerRefused) {
        return end(l, IOTC_FWD_LOCAL_WHY_PROTOCOL);
    }
    while (i < l->n_out && l->cfg.out_ids[i] != id) {
        i++;
    }
    if (i == l->n_out || i >= l->n_sent) {
        return end(l, IOTC_FWD_LOCAL_WHY_PROTOCOL);   /* not in flight on this connection */
    }
    reason = reasons.reasonCodeLength != 0U ? reasons.reasonCode[0] : 0U;
    memmove(&l->cfg.out_ids[i], &l->cfg.out_ids[i + 1U], (size_t)(l->n_out - i - 1U) * sizeof(uint16_t));
    l->n_out--;
    l->n_sent--;
    if (l->cfg.on_puback != NULL) {
        l->cfg.on_puback(l->cfg.ctx, id, reason);
    }
    return IOTC_LEG_OK;
}

/* A PUBLISH's properties the forwarder passes on (FWD-13): true if it has
 * any. The others are skipped; one that can't be read ends the reading, as
 * the client's own reader does (session.c). */
static bool read_props(const MQTTPropBuilder_t *props, iotc_props_t *out)
{
    MQTTPropBuilder_t p = *props;
    size_t index = 0;
    uint8_t type;
    bool any = false;

    memset(out, 0, sizeof(*out));
    if (p.pBuffer == NULL) {
        return false;
    }
    while (MQTT_GetNextPropertyType(&p, &index, &type) == MQTTSuccess) {
        MQTTStatus_t status;

        if (type == MQTT_PAYLOAD_FORMAT_ID) {
            status = MQTTPropGet_PayloadFormatIndicator(&p, &index, &out->payload_format);
        } else if (type == MQTT_MSG_EXPIRY_ID) {
            status = MQTTPropGet_MessageExpiryInterval(&p, &index, &out->expiry_s);
        } else if (type == MQTT_CONTENT_TYPE_ID) {
            size_t len = 0;

            status = MQTTPropGet_ContentType(&p, &index, &out->content_type, &len);
            out->content_type_len = (uint16_t)(len > UINT16_MAX ? UINT16_MAX : len);
        } else {
            if (MQTT_SkipNextProperty(&p, &index) != MQTTSuccess) {
                break;
            }
            continue;
        }
        if (status != MQTTSuccess) {
            break;
        }
        any = true;
    }
    return any;
}

static iotc_leg_status_t on_publish(iotc_leg_t *l, const MQTTPacketInfo_t *p)
{
    MQTTPublishInfo_t info;
    MQTTPropBuilder_t props;
    iotc_props_t got;
    uint16_t id = 0;
    iotc_leg_msg_t m;

    memset(&info, 0, sizeof(info));
    memset(&props, 0, sizeof(props));
    if (MQTT_DeserializePublish(p, &id, &info, &props, (uint32_t)l->cfg.rx_size, 0) != MQTTSuccess ||
        info.qos == MQTTQoS2 || info.topicNameLength > UINT16_MAX) {
        return end(l, IOTC_FWD_LOCAL_WHY_PROTOCOL);   /* QoS 2 can't come: the subscription is QoS 1 */
    }
    if (info.qos == MQTTQoS1) {
        if (l->unacked >= l->cfg.receive_max) {
            return end(l, IOTC_FWD_LOCAL_WHY_OVERRUN);
        }
        l->unacked++;
    }
    memset(&m, 0, sizeof(m));
    m.packet_id = info.qos == MQTTQoS1 ? id : 0U;
    m.qos = (uint8_t)info.qos;
    m.dup = info.dup;
    m.retain = info.retain;
    m.topic = info.pTopicName;
    m.topic_len = (uint16_t)info.topicNameLength;
    m.payload = (const uint8_t *)info.pPayload;
    m.payload_len = info.payloadLength;
    m.props = read_props(&props, &got) ? &got : NULL;
    if (l->cfg.on_message != NULL) {
        l->cfg.on_message(l->cfg.ctx, &m);
    }
    return IOTC_LEG_OK;
}

static iotc_leg_status_t handle(iotc_leg_t *l, MQTTPacketInfo_t *p, uint32_t now_ms)
{
    uint8_t type = (p->type & 0xF0U) == MQTT_PACKET_TYPE_PUBLISH ? MQTT_PACKET_TYPE_PUBLISH : p->type;

    switch (type) {
    case MQTT_PACKET_TYPE_CONNACK:
        return l->state == IOTC_FWD_LOCAL_CONNECTING ? on_connack(l, p, now_ms)
                                                     : end(l, IOTC_FWD_LOCAL_WHY_PROTOCOL);
    case MQTT_PACKET_TYPE_SUBACK:
        return l->state == IOTC_FWD_LOCAL_SUBSCRIBING ? on_suback(l, p) : end(l, IOTC_FWD_LOCAL_WHY_PROTOCOL);
    case MQTT_PACKET_TYPE_PUBLISH:
        return connected(l) ? on_publish(l, p) : end(l, IOTC_FWD_LOCAL_WHY_PROTOCOL);
    case MQTT_PACKET_TYPE_PUBACK:
        return ready(l) ? on_puback(l, p) : end(l, IOTC_FWD_LOCAL_WHY_PROTOCOL);
    case MQTT_PACKET_TYPE_PINGRESP:
        if (!connected(l) || p->remainingLength != 0U) {
            return end(l, IOTC_FWD_LOCAL_WHY_PROTOCOL);
        }
        l->ping_out = false;
        return IOTC_LEG_OK;
    case MQTT_PACKET_TYPE_DISCONNECT:
        return end(l, IOTC_FWD_LOCAL_WHY_SERVER);
    default:
        return end(l, IOTC_FWD_LOCAL_WHY_PROTOCOL);
    }
}

uint8_t *iotc_leg_rx_space(iotc_leg_t *l, size_t *room)
{
    *room = l->cfg.rx_size - l->rx_len;
    return &l->cfg.rx[l->rx_len];
}

iotc_leg_status_t iotc_leg_received(iotc_leg_t *l, size_t n, uint32_t now_ms)
{
    if (l->state == IOTC_FWD_LOCAL_IDLE || n > l->cfg.rx_size - l->rx_len) {
        return IOTC_LEG_ARG;
    }
    l->rx_len += n;
    while (l->rx_len != 0U) {
        MQTTPacketInfo_t p;
        size_t have = l->rx_len;
        size_t total;
        MQTTStatus_t s;

        memset(&p, 0, sizeof(p));
        s = MQTT_ProcessIncomingPacketTypeAndLength(l->cfg.rx, &have, &p);
        if (s == MQTTNeedMoreBytes) {
            break;
        }
        if (s != MQTTSuccess) {
            return end(l, IOTC_FWD_LOCAL_WHY_PROTOCOL);
        }
        total = p.headerLength + p.remainingLength;
        if (total > l->cfg.rx_size) {
            return end(l, IOTC_FWD_LOCAL_WHY_TOO_LARGE);   /* despite our Maximum Packet Size */
        }
        if (l->rx_len < total) {
            break;
        }
        p.pRemainingData = &l->cfg.rx[p.headerLength];
        if (handle(l, &p, now_ms) != IOTC_LEG_OK) {
            return IOTC_LEG_ENDED;
        }
        memmove(l->cfg.rx, &l->cfg.rx[total], l->rx_len - total);
        l->rx_len -= total;
    }
    return IOTC_LEG_OK;
}

iotc_leg_status_t iotc_leg_ack(iotc_leg_t *l, uint16_t packet_id, uint32_t now_ms)
{
    MQTTFixedBuffer_t room = tx_room(l);

    if (!connected(l) || l->unacked == 0U || packet_id == 0U) {
        return IOTC_LEG_ARG;
    }
    /* Remaining Length 2: reason Success, no properties (MQTT 5, 3.4.2.1). */
    if (room.size < 4U || MQTT_SerializeAck(&room, MQTT_PACKET_TYPE_PUBACK, packet_id, NULL, NULL) != MQTTSuccess) {
        return IOTC_LEG_TX_FULL;
    }
    l->unacked--;
    queued(l, 4U, now_ms);
    return IOTC_LEG_OK;
}

static bool id_in_flight(const iotc_leg_t *l, uint16_t id)
{
    for (uint16_t i = 0; i < l->n_out; i++) {
        if (l->cfg.out_ids[i] == id) {
            return true;
        }
    }
    return false;
}

static uint16_t new_id(iotc_leg_t *l)
{
    uint16_t id;

    do {
        id = l->next_id;
        l->next_id = l->next_id == UINT16_MAX ? (uint16_t)(SUB_ID + 1U) : (uint16_t)(l->next_id + 1U);
    } while (id_in_flight(l, id));   /* ends: at most out_max of 65534 are */
    return id;
}

/* A down publish's properties, into buf (IOTC_LEG_PROPS_MAX bytes); false
 * if they can't be built. *used: whether there are any. */
static bool build_props(const iotc_props_t *p, MQTTPropBuilder_t *b, uint8_t *buf, bool *used)
{
    MQTTStatus_t status;

    *used = p != NULL && (p->content_type != NULL || p->payload_format != 0U || p->expiry_s != 0U);
    if (!*used) {
        return true;
    }
    if (p->payload_format > 1U || (p->content_type != NULL && p->content_type_len > IOTC_CONTENT_TYPE_MAX)) {
        return false;
    }
    status = MQTTPropertyBuilder_Init(b, buf, IOTC_LEG_PROPS_MAX);
    if (status == MQTTSuccess && p->payload_format == 1U) {
        status = MQTTPropAdd_PayloadFormat(b, true, NULL);
    }
    if (status == MQTTSuccess && p->expiry_s != 0U) {
        status = MQTTPropAdd_MessageExpiry(b, p->expiry_s, NULL);
    }
    if (status == MQTTSuccess && p->content_type != NULL) {
        status = MQTTPropAdd_ContentType(b, p->content_type, p->content_type_len, NULL);
    }
    return status == MQTTSuccess;
}

iotc_leg_status_t iotc_leg_publish(iotc_leg_t *l, const iotc_leg_msg_t *m, uint16_t *packet_id,
                                   uint32_t now_ms)
{
    MQTTPublishInfo_t info;
    MQTTPropBuilder_t props;
    uint8_t props_buf[IOTC_LEG_PROPS_MAX];
    bool has_props = false;
    MQTTFixedBuffer_t room;
    uint32_t remaining = 0;
    uint32_t size = 0;
    bool again = m->packet_id != 0U;
    uint16_t id = 0;

    if (!ready(l) || m->qos > 1U || (m->qos == 0U && again) || m->topic == NULL || m->topic_len == 0U ||
        (m->payload == NULL && m->payload_len != 0U)) {
        return IOTC_LEG_ARG;
    }
    if (m->qos == 1U) {
        if (again ? l->n_sent >= l->n_out || l->cfg.out_ids[l->n_sent] != m->packet_id : l->n_sent != l->n_out) {
            return IOTC_LEG_ARG;   /* not the next to send again, or new ones before them */
        }
        if (l->n_sent >= l->server.receive_max || (!again && l->n_out >= l->cfg.out_max)) {
            return IOTC_LEG_FULL;
        }
    }
    if (m->retain && !l->server.retain) {
        return IOTC_LEG_NO_RETAIN;
    }
    memset(&props, 0, sizeof(props));
    if (!build_props(m->props, &props, props_buf, &has_props)) {
        return IOTC_LEG_ARG;
    }
    memset(&info, 0, sizeof(info));
    info.qos = m->qos == 1U ? MQTTQoS1 : MQTTQoS0;
    info.retain = m->retain;
    info.dup = again;
    info.pTopicName = m->topic;
    info.topicNameLength = m->topic_len;
    info.pPayload = m->payload;
    info.payloadLength = m->payload_len;
    if (MQTT_GetPublishPacketSize(&info, has_props ? &props : NULL, &remaining, &size, l->server.max_packet) !=
            MQTTSuccess ||
        size > l->cfg.tx_size - IOTC_LEG_TX_SPARE) {
        return IOTC_LEG_TOO_LARGE;
    }
    room = tx_room(l);
    if (size > room.size) {
        return IOTC_LEG_TX_FULL;
    }
    id = m->qos == 0U ? 0U : again ? m->packet_id : new_id(l);
    if (MQTT_SerializePublish(&info, has_props ? &props : NULL, id, remaining, &room) != MQTTSuccess) {
        return IOTC_LEG_ARG;   /* the topic: the caller checks it */
    }
    if (m->qos == 1U) {
        if (!again) {
            l->cfg.out_ids[l->n_out++] = id;
        }
        l->n_sent++;
    }
    if (packet_id != NULL) {
        *packet_id = id;
    }
    queued(l, size, now_ms);
    return IOTC_LEG_OK;
}

iotc_leg_status_t iotc_leg_tick(iotc_leg_t *l, uint32_t now_ms, uint32_t *next_ms)
{
    uint32_t ka = (uint32_t)l->server.keep_alive_s * 1000U;
    MQTTFixedBuffer_t room;

    *next_ms = now_ms + 1000U;
    if (l->state == IOTC_FWD_LOCAL_IDLE) {
        return IOTC_LEG_OK;
    }
    if (!ready(l)) {
        if ((int32_t)(now_ms - (l->opened_ms + IOTC_LEG_CONNECT_TIMEOUT_MS)) >= 0) {
            return end(l, IOTC_FWD_LOCAL_WHY_TIMEOUT);
        }
        *next_ms = l->opened_ms + IOTC_LEG_CONNECT_TIMEOUT_MS;
        return IOTC_LEG_OK;
    }
    if (ka == 0U) {
        return IOTC_LEG_OK;
    }
    if (l->ping_out) {
        if ((int32_t)(now_ms - (l->ping_ms + ka)) >= 0) {
            return end(l, IOTC_FWD_LOCAL_WHY_TIMEOUT);
        }
        *next_ms = l->ping_ms + ka;
        return IOTC_LEG_OK;
    }
    if ((int32_t)(now_ms - (l->last_tx_ms + ka)) >= 0) {
        room = tx_room(l);
        if (MQTT_SerializePingreq(&room) != MQTTSuccess) {
            *next_ms = now_ms;   /* the send buffer is full: as soon as it has room */
            return IOTC_LEG_TX_FULL;
        }
        l->ping_out = true;
        l->ping_ms = now_ms;
        queued(l, 2U, now_ms);
        *next_ms = now_ms + ka;
        return IOTC_LEG_OK;
    }
    *next_ms = l->last_tx_ms + ka;
    return IOTC_LEG_OK;
}

const uint8_t *iotc_leg_tx(const iotc_leg_t *l, size_t *len)
{
    *len = l->tx_len;
    return l->cfg.tx;
}

void iotc_leg_sent(iotc_leg_t *l, size_t n)
{
    if (n > l->tx_len) {
        n = l->tx_len;
    }
    memmove(l->cfg.tx, &l->cfg.tx[n], l->tx_len - n);
    l->tx_len -= n;
}

iotc_leg_status_t iotc_leg_disconnect(iotc_leg_t *l)
{
    MQTTSuccessFailReasonCode_t normal = MQTT_REASON_DISCONNECT_NORMAL_DISCONNECTION;
    MQTTFixedBuffer_t room = tx_room(l);
    uint32_t remaining = 0;
    uint32_t size = 0;

    if (l->state == IOTC_FWD_LOCAL_IDLE) {
        return IOTC_LEG_ARG;
    }
    if (MQTT_GetDisconnectPacketSize(NULL, &remaining, &size, l->server.max_packet, &normal) != MQTTSuccess ||
        size > room.size || MQTT_SerializeDisconnect(NULL, &normal, remaining, &room) != MQTTSuccess) {
        return IOTC_LEG_TX_FULL;
    }
    l->tx_len += size;
    return IOTC_LEG_OK;
}

void iotc_leg_close(iotc_leg_t *l, iotc_fwd_local_why_t why)
{
    l->state = IOTC_FWD_LOCAL_IDLE;
    l->why = why;
    l->rx_len = 0;
    l->unacked = 0;
    l->n_sent = 0;   /* in flight, but not on the next connection */
    l->ping_out = false;
}
