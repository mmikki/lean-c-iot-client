#include "mqtt_conn.h"

#include <string.h>

MQTTStatus_t mqtt_conn_start(mqtt_conn_t *c, NetworkContext_t *n, const MQTTConnectInfo_t *info,
                             mqtt_conn_props_t *props)
{
    uint8_t buffer[MQTT_CONN_MAX_CONNECT];
    MQTTFixedBuffer_t fixed = { .pBuffer = buffer, .size = sizeof(buffer) };
    MQTTStatus_t status;

    memset(c, 0, sizeof(*c));
#if POC_MQTT5
    uint32_t remaining = 0, size = 0;
    status = MQTT_GetConnectPacketSize(info, NULL, props, NULL, &remaining, &size);
    if (status == MQTTSuccess && size > sizeof(buffer)) {
        status = MQTTNoMemory;
    }
    if (status == MQTTSuccess) {
        status = MQTT_SerializeConnect(info, NULL, props, NULL, remaining, &fixed);
    }
#else
    size_t remaining = 0, size = 0;
    (void) props;
    status = MQTT_GetConnectPacketSize(info, NULL, &remaining, &size);
    if (status == MQTTSuccess) {
        status = MQTT_SerializeConnect(info, NULL, remaining, &fixed);
    }
#endif
    if (status == MQTTSuccess && transport_send(n, buffer, size) != (int32_t) size) {
        status = MQTTSendFailed;
    }
    c->connect_len = size;
    return status;
}

/* How many more bytes of CONNACK to read: the fixed header byte and the
 * first length byte, then one length byte at a time, then the rest. */
static MQTTStatus_t bytes_wanted(mqtt_conn_t *c, size_t *wanted)
{
    size_t remaining = 0, multiplier = 1, i;

    if (c->connack_len < 2U) {
        *wanted = 2U - c->connack_len;
        return MQTTSuccess;
    }
    if (c->connack_total == 0U) {
        for (i = 1; i < c->connack_len; i++) {
            remaining += (size_t) (c->connack[i] & 0x7FU) * multiplier;
            if ((c->connack[i] & 0x80U) == 0U) {
                break;
            }
            multiplier *= 128U;
            if (i == 4U) {
                return MQTTBadResponse;   /* at most four length bytes */
            }
        }
        if (i == c->connack_len) {
            *wanted = 1;                  /* another length byte */
            return MQTTSuccess;
        }
        c->connack_total = i + 1U + remaining;
        if (c->connack_total > sizeof(c->connack)) {
            return MQTTBadResponse;
        }
    }
    *wanted = c->connack_total - c->connack_len;
    return MQTTSuccess;
}

MQTTStatus_t mqtt_conn_read(mqtt_conn_t *c, NetworkContext_t *n)
{
    for (;;) {
        size_t wanted = 0;
        int32_t got;
        MQTTStatus_t status = bytes_wanted(c, &wanted);

        if (status != MQTTSuccess) {
            return status;
        }
        if (wanted == 0U) {
            break;
        }
        got = transport_recv(n, &c->connack[c->connack_len], wanted);
        if (got < 0) {
            return MQTTRecvFailed;
        }
        if (got == 0) {
            return MQTTNeedMoreBytes;
        }
        c->connack_len += (size_t) got;
    }
    /* Anything else is coreMQTT's to reject, but it must not make
     * MQTT_Connect() read past what we have. */
    if (c->connack[0] != MQTT_PACKET_TYPE_CONNACK || c->connack_len < 4U) {
        return MQTTBadResponse;
    }
    return MQTTSuccess;
}

uint8_t mqtt_conn_reason_code(const mqtt_conn_t *c)
{
    return c->connack_len >= 4U ? c->connack[3] : 0xFFU;
}

/* MQTT_Connect() reads only the CONNACK we already have. */
int32_t transport_replay_recv(transport_replay_t *r, void *buffer, size_t len)
{
    size_t take = r->rx_len - r->rx_pos < len ? r->rx_len - r->rx_pos : len;

    memcpy(buffer, &r->rx[r->rx_pos], take);
    r->rx_pos += take;
    return (int32_t) take;
}

/* MQTT_Connect() sends its CONNECT into nothing: ours is already sent.
 * After it, its own sends (PUBRELs to resend, QoS 2 only) go out as usual. */
int32_t transport_replay_writev(transport_replay_t *r, size_t len)
{
    if (len > r->tx_discard) {
        return -1;   /* more than the CONNECT: a bug in the connect step */
    }
    r->tx_discard -= len;
    return (int32_t) len;
}

MQTTStatus_t mqtt_conn_finish(mqtt_conn_t *c, MQTTContext_t *ctx, NetworkContext_t *n,
                              const MQTTConnectInfo_t *info, mqtt_conn_props_t *props,
                              bool *session_present)
{
    transport_replay_t replay = {
        .rx = c->connack, .rx_len = c->connack_len, .tx_discard = c->connect_len,
    };
    MQTTStatus_t status;

    n->replay = &replay;
#if POC_MQTT5
    status = MQTT_Connect(ctx, info, NULL, 0U, session_present, props, NULL);
#else
    (void) props;
    status = MQTT_Connect(ctx, info, NULL, 0U, session_present);
#endif
    n->replay = NULL;
    if (status == MQTTSuccess && (replay.tx_discard != 0U || replay.rx_pos != replay.rx_len)) {
        status = MQTTIllegalState;   /* coreMQTT's CONNECT differed from ours */
    }
    return status;
}

void mqtt_conn_reset(MQTTContext_t *ctx, NetworkContext_t *n)
{
#if POC_MQTT5
    /* MQTT_Disconnect() sets "not connected", then sends DISCONNECT, which
     * the replay mode discards: the connection is already gone. */
    transport_replay_t discard = { .tx_discard = SIZE_MAX };

    if (ctx->connectStatus != MQTTNotConnected) {
        n->replay = &discard;
        (void) MQTT_Disconnect(ctx, NULL, NULL);
        n->replay = NULL;
    }
#else
    /* coreMQTT 2.3.1 connects again from any state. */
    (void) ctx;
    (void) n;
#endif
}
