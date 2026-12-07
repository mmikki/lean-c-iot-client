#include "mqtt_conn.h"

#include <string.h>

MQTTStatus_t mqtt_conn_start(mqtt_conn_t *c, NetworkContext_t *n, const MQTTConnectInfo_t *info)
{
    uint8_t buffer[MQTT_CONN_MAX_CONNECT];
    MQTTFixedBuffer_t fixed = { .pBuffer = buffer, .size = sizeof(buffer) };
    size_t remaining = 0, size = 0;
    MQTTStatus_t status;

    memset(c, 0, sizeof(*c));
    status = MQTT_GetConnectPacketSize(info, NULL, &remaining, &size);
    if (status == MQTTSuccess) {
        status = MQTT_SerializeConnect(info, NULL, remaining, &fixed);
    }
    if (status == MQTTSuccess && transport_send(n, buffer, size) != (int32_t) size) {
        status = MQTTSendFailed;
    }
    c->connect_len = size;
    return status;
}

MQTTStatus_t mqtt_conn_read(mqtt_conn_t *c, NetworkContext_t *n)
{
    while (c->connack_len < sizeof(c->connack)) {
        int32_t got = transport_recv(n, &c->connack[c->connack_len],
                                     sizeof(c->connack) - c->connack_len);
        if (got < 0) {
            return MQTTRecvFailed;
        }
        if (got == 0) {
            return MQTTNeedMoreBytes;
        }
        c->connack_len += (size_t) got;
    }
    /* Anything else is coreMQTT's to reject, but it must not make
     * MQTT_Connect() read past these four bytes. */
    if (c->connack[0] != MQTT_PACKET_TYPE_CONNACK || c->connack[1] != 2U) {
        return MQTTBadResponse;
    }
    return MQTTSuccess;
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
                              const MQTTConnectInfo_t *info, bool *session_present)
{
    transport_replay_t replay = {
        .rx = c->connack, .rx_len = c->connack_len, .tx_discard = c->connect_len,
    };
    MQTTStatus_t status;

    n->replay = &replay;
    status = MQTT_Connect(ctx, info, NULL, 0U, session_present);
    n->replay = NULL;
    if (status == MQTTSuccess && (replay.tx_discard != 0U || replay.rx_pos != replay.rx_len)) {
        status = MQTTIllegalState;   /* coreMQTT's CONNECT differed from ours */
    }
    return status;
}
