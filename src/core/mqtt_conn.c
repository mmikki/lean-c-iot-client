/*
 * CONNECT and CONNACK as steps of the state machine (D-14), with coreMQTT's
 * public API only: PoC-2's, as the spike used it. core.h explains the
 * split.
 *
 * MQTT 3.1.1's CONNACK is always four bytes; MQTT 5's carries properties,
 * so its length is read from its header.
 */
#include <string.h>

#include "core.h"
#include "transport.h"

/* --- coreMQTT's transport: the replay mode, or the transport --------------- */

/* Connected: drop the rest of a packet too large for the buffer (MQTT-8),
 * then read no more than the send queue can answer (core.h). */
static int32_t recv_live(NetworkContext_t *n, uint8_t *buf, size_t len)
{
    size_t room = iotc_transport_tx_room(n);
    size_t cap = room > IOTC_ACK_ROOM ? 2U * (room - IOTC_ACK_ROOM) : 0U;
    int32_t got;

    while (n->discard != 0U && len != 0U) {
        got = iotc_transport_recv(n, buf, len < n->discard ? len : n->discard);
        if (got <= 0) {
            return got;
        }
        n->discard -= (uint32_t)got;
        n->rx_bytes += (uint32_t)got;
    }
    if (len > cap) {
        len = cap;
    }
    if (len == 0U || n->discard != 0U) {
        return 0;
    }
    got = iotc_transport_recv(n, buf, len);
    if (got > 0) {
        n->rx_bytes += (uint32_t)got;
    }
    return got;
}

int32_t iotc_mqtt_recv(NetworkContext_t *n, void *buf, size_t len)
{
    iotc_replay_t *r = n->replay;
    size_t take;

    if (r == NULL) {
        return recv_live(n, buf, len);
    }
    /* MQTT_Connect() reads only the CONNACK already received. */
    take = r->rx_len - r->rx_pos < len ? r->rx_len - r->rx_pos : len;
    memcpy(buf, &r->rx[r->rx_pos], take);
    r->rx_pos += take;
    return (int32_t)take;
}

int32_t iotc_mqtt_writev(NetworkContext_t *n, TransportOutVector_t *v, size_t count)
{
    iotc_replay_t *r = n->replay;
    size_t total = 0;

    if (r == NULL) {
        return iotc_transport_writev(n, v, count);
    }
    /* MQTT_Connect()'s CONNECT goes into nothing: ours is already sent. */
    for (size_t i = 0; i < count; i++) {
        total += v[i].iov_len;
    }
    if (total > r->tx_discard) {
        return -1;   /* more than the CONNECT: a bug in the connect step */
    }
    r->tx_discard -= total;
    return (int32_t)total;
}

int32_t iotc_mqtt_send(NetworkContext_t *n, const void *buf, size_t len)
{
    TransportOutVector_t v = { buf, len };

    return iotc_mqtt_writev(n, &v, 1);
}

/* --- The steps ------------------------------------------------------------------ */

MQTTStatus_t iotc_mqtt_conn_start(iotc_mqtt_conn_t *c, MQTTContext_t *ctx, NetworkContext_t *n,
                                  const MQTTConnectInfo_t *info, const MQTTPropBuilder_t *props)
{
    uint32_t remaining = 0;
    uint32_t size = 0;
    MQTTStatus_t status;
    TransportOutVector_t v;

    memset(c, 0, sizeof(*c));
    status = MQTT_GetConnectPacketSize(info, NULL, props, NULL, &remaining, &size);
    if (status == MQTTSuccess && size > ctx->networkBuffer.size) {
        status = MQTTNoMemory;
    }
    if (status == MQTTSuccess) {
        status = MQTT_SerializeConnect(info, NULL, props, NULL, remaining, &ctx->networkBuffer);
    }
    if (status != MQTTSuccess) {
        return status;
    }
    v.iov_base = ctx->networkBuffer.pBuffer;
    v.iov_len = size;
    if (iotc_transport_writev(n, &v, 1) != (int32_t)size) {
        return MQTTSendFailed;
    }
    c->connect_len = size;
    return MQTTSuccess;
}

/* How many more bytes of CONNACK to read: the fixed header byte and the
 * first length byte, then one length byte at a time, then the rest. */
static MQTTStatus_t bytes_wanted(iotc_mqtt_conn_t *c, size_t *wanted)
{
    if (c->connack_len < 2U) {
        *wanted = 2U - c->connack_len;
        return MQTTSuccess;
    }
    if (c->connack_total == 0U) {
        size_t remaining = 0;
        size_t multiplier = 1;
        size_t i;

        for (i = 1; i < c->connack_len; i++) {
            remaining += (size_t)(c->connack[i] & 0x7FU) * multiplier;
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

MQTTStatus_t iotc_mqtt_conn_read(iotc_mqtt_conn_t *c, NetworkContext_t *n)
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
        got = iotc_transport_recv(n, &c->connack[c->connack_len], wanted);
        if (got < 0) {
            return MQTTRecvFailed;
        }
        if (got == 0) {
            return MQTTNeedMoreBytes;
        }
        c->connack_len += (size_t)got;
    }
    /* Anything else is coreMQTT's to refuse, but it must not make
     * MQTT_Connect() read past what we have. */
    if (c->connack[0] != MQTT_PACKET_TYPE_CONNACK || c->connack_len < 4U) {
        return MQTTBadResponse;
    }
    return MQTTSuccess;
}

uint8_t iotc_mqtt_conn_reason_code(const iotc_mqtt_conn_t *c)
{
    return c->connack_len >= 4U ? c->connack[3] : 0xFFU;
}

MQTTStatus_t iotc_mqtt_conn_finish(const iotc_mqtt_conn_t *c, MQTTContext_t *ctx, NetworkContext_t *n,
                                   const MQTTConnectInfo_t *info, MQTTPropBuilder_t *props,
                                   bool *session_present)
{
    iotc_replay_t replay;
    MQTTStatus_t status;

    replay.rx = c->connack;
    replay.rx_len = c->connack_len;
    replay.rx_pos = 0;
    replay.tx_discard = c->connect_len;
    n->replay = &replay;
    status = MQTT_Connect(ctx, info, NULL, 0U, session_present, props, NULL);
    n->replay = NULL;
    if (status == MQTTSuccess && (replay.tx_discard != 0U || replay.rx_pos != replay.rx_len)) {
        status = MQTTIllegalState;   /* coreMQTT's CONNECT differed from ours */
    }
    return status;
}

void iotc_mqtt_conn_reset(MQTTContext_t *ctx, NetworkContext_t *n)
{
    /* MQTT_Disconnect() sets "not connected", then sends DISCONNECT, which
     * the replay mode discards: the connection is already gone. */
    iotc_replay_t discard;

    if (ctx->connectStatus == MQTTNotConnected) {
        return;
    }
    memset(&discard, 0, sizeof(discard));
    discard.tx_discard = SIZE_MAX;
    n->replay = &discard;
    (void)MQTT_Disconnect(ctx, NULL, NULL);
    n->replay = NULL;
}
