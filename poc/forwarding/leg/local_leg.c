/*
 * PoC-3, option C: the local leg on coreMQTT's codec (local_leg.h).
 *
 * coreMQTT encodes CONNECT and SUBSCRIBE, finds each packet's length and
 * decodes CONNACK, SUBACK and PUBLISH, with the checks it is fuzzed and
 * proved for. What is ours is the order of things: which packet is allowed
 * when, Receive Maximum, keep-alive, and when to acknowledge.
 */
#include <string.h>

#include "core_mqtt_serializer.h"
#include "local_leg.h"

#define SUB_ID 1U

void ll_init(ll_t *l, const ll_config_t *cfg)
{
    memset(l, 0, sizeof(*l));
    l->cfg = *cfg;
}

/* What we told the broker in CONNECT, for coreMQTT's decoders. */
static void our_properties(const ll_t *l, MQTTConnectionProperties_t *p)
{
    (void)MQTT_InitConnect(p);
    p->receiveMax = l->cfg.receive_max;
    p->maxPacketSize = LL_RX_MAX;
    p->sessionExpiry = l->cfg.session_expiry_s;
}

static MQTTFixedBuffer_t tx_room(ll_t *l)
{
    return (MQTTFixedBuffer_t){ .pBuffer = &l->tx[l->tx_len], .size = sizeof(l->tx) - l->tx_len };
}

static ll_err_t queued(ll_t *l, size_t n, uint32_t now_ms)
{
    l->tx_len += n;
    l->last_tx_ms = now_ms;
    return LL_OK;
}

static ll_err_t fail(ll_t *l, ll_err_t why)
{
    ll_close(l, why);
    return why;
}

ll_err_t ll_open(ll_t *l, uint32_t now_ms)
{
    MQTTConnectInfo_t info = {
        .cleanSession = false,   /* Clean Start 0: resume the session */
        .keepAliveSeconds = l->cfg.keep_alive_s,
        .pClientIdentifier = l->cfg.client_id,
        .clientIdentifierLength = strlen(l->cfg.client_id),
    };
    uint8_t buf[32];
    MQTTPropBuilder_t props;
    MQTTFixedBuffer_t room;
    uint32_t remaining = 0, size = 0;

    if (l->state != LL_IDLE || l->cfg.receive_max == 0U) {
        return LL_E_ARG;
    }
    l->rx_len = 0;
    l->tx_len = 0;
    l->unacked = 0;
    l->ping_out = false;
    l->error = LL_OK;
    if (MQTTPropertyBuilder_Init(&props, buf, sizeof(buf)) != MQTTSuccess ||
        MQTTPropAdd_SessionExpiry(&props, l->cfg.session_expiry_s, NULL) != MQTTSuccess ||
        MQTTPropAdd_ReceiveMax(&props, l->cfg.receive_max, NULL) != MQTTSuccess ||
        MQTTPropAdd_MaxPacketSize(&props, LL_RX_MAX, NULL) != MQTTSuccess ||
        MQTT_GetConnectPacketSize(&info, NULL, &props, NULL, &remaining, &size) != MQTTSuccess) {
        return LL_E_ARG;
    }
    room = tx_room(l);
    if (size > room.size || MQTT_SerializeConnect(&info, NULL, &props, NULL, remaining, &room) != MQTTSuccess) {
        return LL_E_ARG;
    }
    l->state = LL_CONNECTING;
    l->opened_ms = now_ms;
    return queued(l, size, now_ms);
}

static ll_err_t subscribe(ll_t *l, uint32_t now_ms)
{
    MQTTSubscribeInfo_t sub = {
        .qos = MQTTQoS1,
        .pTopicFilter = l->cfg.filter,
        .topicFilterLength = strlen(l->cfg.filter),
        .retainAsPublishedOption = true,
        .retainHandlingOption = retainSendOnSub,
    };
    MQTTFixedBuffer_t room = tx_room(l);
    uint32_t remaining = 0, size = 0;

    if (MQTT_GetSubscribePacketSize(&sub, 1, NULL, &remaining, &size, LL_TX_MAX) != MQTTSuccess ||
        size > room.size || MQTT_SerializeSubscribe(&sub, 1, NULL, SUB_ID, remaining, &room) != MQTTSuccess) {
        return LL_E_TX_FULL;
    }
    l->state = LL_SUBSCRIBING;
    l->opened_ms = now_ms;   /* the SUBACK's deadline */
    return queued(l, size, now_ms);
}

static ll_err_t on_connack(ll_t *l, MQTTPacketInfo_t *p, uint32_t now_ms)
{
    MQTTConnectionProperties_t props;
    bool session_present = false;
    MQTTStatus_t s;

    our_properties(l, &props);
    s = MQTT_DeserializeConnAck(p, &session_present, NULL, &props);
    if (s == MQTTServerRefused) {
        return LL_E_REFUSED;
    }
    if (s != MQTTSuccess) {
        return LL_E_PROTOCOL;
    }
    if (!session_present) {
        /* A new session: no subscription either (PoC-3 finding 8). */
        ll_err_t e = subscribe(l, now_ms);
        if (e != LL_OK) {
            return e;
        }
    } else {
        l->state = LL_READY;
    }
    if (l->cfg.on_ready != NULL) {
        l->cfg.on_ready(l->cfg.ctx, session_present);
    }
    return LL_OK;
}

static ll_err_t on_suback(ll_t *l, MQTTPacketInfo_t *p)
{
    MQTTConnectionProperties_t props;
    MQTTReasonCodeInfo_t reasons = { 0 };
    uint16_t id = 0;
    MQTTStatus_t s;

    our_properties(l, &props);
    s = MQTT_DeserializeAck(p, &id, &reasons, NULL, &props);
    if (s == MQTTServerRefused || (s == MQTTSuccess && reasons.reasonCodeLength == 1U &&
                                   reasons.reasonCode[0] >= 0x80U)) {
        return LL_E_REFUSED;
    }
    if (s != MQTTSuccess || id != SUB_ID || reasons.reasonCodeLength != 1U) {
        return LL_E_PROTOCOL;
    }
    l->state = LL_READY;
    return LL_OK;
}

static ll_err_t on_publish(ll_t *l, MQTTPacketInfo_t *p)
{
    MQTTPublishInfo_t info = { 0 };
    uint16_t id = 0;
    ll_msg_t m;

    if (MQTT_DeserializePublish(p, &id, &info, NULL, LL_RX_MAX, 0) != MQTTSuccess ||
        info.qos == MQTTQoS2 || info.topicNameLength > UINT16_MAX) {
        return LL_E_PROTOCOL;   /* QoS 2 can't come: the subscription is QoS 1 */
    }
    if (info.qos == MQTTQoS1) {
        if (l->unacked >= l->cfg.receive_max) {
            return LL_E_OVERRUN;
        }
        l->unacked++;
    }
    m = (ll_msg_t){
        .packet_id = info.qos == MQTTQoS1 ? id : 0U,
        .qos = (uint8_t)info.qos,
        .dup = info.dup,
        .retain = info.retain,
        .topic = info.pTopicName,
        .topic_len = (uint16_t)info.topicNameLength,
        .payload = info.pPayload,
        .payload_len = info.payloadLength,
    };
    if (l->cfg.on_message != NULL) {
        l->cfg.on_message(l->cfg.ctx, &m);
    }
    return LL_OK;
}

static ll_err_t handle(ll_t *l, MQTTPacketInfo_t *p, uint32_t now_ms)
{
    uint8_t type = (p->type & 0xF0U) == MQTT_PACKET_TYPE_PUBLISH ? MQTT_PACKET_TYPE_PUBLISH : p->type;

    switch (type) {
    case MQTT_PACKET_TYPE_CONNACK:
        return l->state == LL_CONNECTING ? on_connack(l, p, now_ms) : LL_E_PROTOCOL;
    case MQTT_PACKET_TYPE_SUBACK:
        return l->state == LL_SUBSCRIBING ? on_suback(l, p) : LL_E_PROTOCOL;
    case MQTT_PACKET_TYPE_PUBLISH:
        return l->state >= LL_SUBSCRIBING ? on_publish(l, p) : LL_E_PROTOCOL;
    case MQTT_PACKET_TYPE_PINGRESP:
        if (l->state < LL_SUBSCRIBING || p->remainingLength != 0U) {
            return LL_E_PROTOCOL;
        }
        l->ping_out = false;
        return LL_OK;
    case MQTT_PACKET_TYPE_DISCONNECT:
        return LL_E_SERVER;
    default:
        return LL_E_PROTOCOL;
    }
}

uint8_t *ll_rx_space(ll_t *l, size_t *room)
{
    *room = sizeof(l->rx) - l->rx_len;
    return &l->rx[l->rx_len];
}

ll_err_t ll_received(ll_t *l, size_t n, uint32_t now_ms)
{
    if (l->state == LL_IDLE || n > sizeof(l->rx) - l->rx_len) {
        return LL_E_ARG;
    }
    l->rx_len += n;
    while (l->rx_len != 0U) {
        MQTTPacketInfo_t p = { 0 };
        size_t have = l->rx_len;
        size_t total;
        MQTTStatus_t s = MQTT_ProcessIncomingPacketTypeAndLength(l->rx, &have, &p);
        ll_err_t e;

        if (s == MQTTNeedMoreBytes) {
            break;
        }
        if (s != MQTTSuccess) {
            return fail(l, LL_E_PROTOCOL);
        }
        total = p.headerLength + p.remainingLength;
        if (total > sizeof(l->rx)) {
            return fail(l, LL_E_TOO_LARGE);
        }
        if (l->rx_len < total) {
            break;
        }
        p.pRemainingData = &l->rx[p.headerLength];
        e = handle(l, &p, now_ms);
        if (e != LL_OK) {
            return fail(l, e);
        }
        memmove(l->rx, &l->rx[total], l->rx_len - total);
        l->rx_len -= total;
    }
    return LL_OK;
}

ll_err_t ll_ack(ll_t *l, uint16_t packet_id, uint32_t now_ms)
{
    MQTTFixedBuffer_t room = tx_room(l);

    if (l->state < LL_SUBSCRIBING || l->unacked == 0U || packet_id == 0U) {
        return LL_E_ARG;
    }
    /* Remaining Length 2: reason Success, no properties (MQTT 5, 3.4.2.1). */
    if (room.size < 4U || MQTT_SerializeAck(&room, MQTT_PACKET_TYPE_PUBACK, packet_id, NULL, NULL) != MQTTSuccess) {
        return LL_E_TX_FULL;
    }
    l->unacked--;
    return queued(l, 4U, now_ms);
}

ll_err_t ll_tick(ll_t *l, uint32_t now_ms, uint32_t *next_ms)
{
    uint32_t ka = (uint32_t)l->cfg.keep_alive_s * 1000U;
    MQTTFixedBuffer_t room;

    *next_ms = now_ms + 1000U;
    if (l->state == LL_IDLE) {
        return LL_OK;
    }
    if (l->state != LL_READY) {
        if ((int32_t)(now_ms - (l->opened_ms + LL_CONNECT_TIMEOUT_MS)) >= 0) {
            return fail(l, LL_E_TIMEOUT);
        }
        *next_ms = l->opened_ms + LL_CONNECT_TIMEOUT_MS;
        return LL_OK;
    }
    if (ka == 0U) {
        return LL_OK;
    }
    if (l->ping_out) {
        if ((int32_t)(now_ms - (l->ping_ms + ka)) >= 0) {
            return fail(l, LL_E_TIMEOUT);
        }
        *next_ms = l->ping_ms + ka;
        return LL_OK;
    }
    if ((int32_t)(now_ms - (l->last_tx_ms + ka)) >= 0) {
        room = tx_room(l);
        if (MQTT_SerializePingreq(&room) != MQTTSuccess) {
            return LL_E_TX_FULL;   /* tried again at the next tick */
        }
        l->ping_out = true;
        l->ping_ms = now_ms;
        (void)queued(l, 2U, now_ms);
        *next_ms = now_ms + ka;
        return LL_OK;
    }
    *next_ms = l->last_tx_ms + ka;
    return LL_OK;
}

const uint8_t *ll_tx(const ll_t *l, size_t *len)
{
    *len = l->tx_len;
    return l->tx;
}

void ll_sent(ll_t *l, size_t n)
{
    if (n > l->tx_len) {
        n = l->tx_len;
    }
    memmove(l->tx, &l->tx[n], l->tx_len - n);
    l->tx_len -= n;
}

ll_err_t ll_disconnect(ll_t *l)
{
    MQTTSuccessFailReasonCode_t normal = MQTT_REASON_DISCONNECT_NORMAL_DISCONNECTION;
    MQTTFixedBuffer_t room = tx_room(l);
    uint32_t remaining = 0, size = 0;

    if (l->state == LL_IDLE) {
        return LL_E_ARG;
    }
    if (MQTT_GetDisconnectPacketSize(NULL, &remaining, &size, LL_TX_MAX, &normal) != MQTTSuccess ||
        size > room.size || MQTT_SerializeDisconnect(NULL, &normal, remaining, &room) != MQTTSuccess) {
        return LL_E_TX_FULL;
    }
    l->tx_len += size;
    return LL_OK;
}

void ll_close(ll_t *l, ll_err_t why)
{
    l->state = LL_IDLE;
    l->error = why;
    l->rx_len = 0;
    l->unacked = 0;
    l->ping_out = false;
}
