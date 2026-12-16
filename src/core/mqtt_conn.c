/*
 * CONNECT and CONNACK as steps of the state machine (D-14), with coreMQTT's
 * public API only: PoC-2's, as the spike used it. core.h explains the
 * split.
 *
 * MQTT 3.1.1's CONNACK is always four bytes; MQTT 5's carries properties,
 * so its length is read from its header.
 */
#include <stddef.h>
#include <string.h>

#include "core.h"
#include "mqtt_api.h"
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

#if IOTC_MQTT_V311
    /* coreMQTT 2.3.1 drops a packet too large for its buffer itself: it
     * reads the rest into the buffer's start, all in one call, and ends the
     * connection if it hasn't all arrived. Its reads there are answered at
     * once instead, and the transport drops the bytes as they arrive. Its
     * other reads go to the buffer's start only when it is empty. */
    iotc_t *c = (iotc_t *)((char *)n - offsetof(iotc_t, net));

    if (r == NULL && n->skip == 0U && (uint8_t *)buf == c->buffer && c->mqtt.index != 0U &&
        iotc_session_drop_too_large(c)) {
        n->skip = n->discard;
    }
    if (n->skip != 0U) {
        take = len < n->skip ? len : n->skip;
        n->skip -= (uint32_t)take;
        return (int32_t)take;
    }
#endif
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

MQTTStatus_t iotc_mqtt_conn_start(iotc_t *c)
{
    MQTTContext_t *ctx = &c->mqtt;
#if IOTC_MQTT_V311
    size_t remaining = 0;
    size_t size = 0;
#else
    uint32_t remaining = 0;
    uint32_t size = 0;
#endif
    MQTTStatus_t status;
    TransportOutVector_t v;

    memset(&c->conn, 0, sizeof(c->conn));
#if IOTC_MQTT_V311
    status = MQTT_GetConnectPacketSize(&c->connect_info, c->will, &remaining, &size);
#else
    status = MQTT_GetConnectPacketSize(&c->connect_info, c->will, &c->connect_props, NULL, &remaining, &size);
#endif
    if (status == MQTTSuccess && size > ctx->networkBuffer.size) {
        status = MQTTNoMemory;
    }
    if (status == MQTTSuccess) {
#if IOTC_MQTT_V311
        status = MQTT_SerializeConnect(&c->connect_info, c->will, remaining, &ctx->networkBuffer);
#else
        status = MQTT_SerializeConnect(&c->connect_info, c->will, &c->connect_props, NULL, remaining,
                                       &ctx->networkBuffer);
#endif
    }
    if (status != MQTTSuccess) {
        return status;
    }
    v.iov_base = ctx->networkBuffer.pBuffer;
    v.iov_len = size;
    if (iotc_transport_writev(&c->net, &v, 1) != (int32_t)size) {
        return MQTTSendFailed;
    }
    c->conn.connect_len = size;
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
#if IOTC_MQTT_V311
    /* As MQTT 5 names the same refusals. */
    static const uint8_t as_v5[] = { 0x00, 0x84, 0x85, 0x88, 0x86, 0x87 };

    if (c->connack_len >= 4U) {
        return c->connack[3] < sizeof(as_v5) ? as_v5[c->connack[3]] : 0x80U;
    }
    return 0xFFU;
#else
    return c->connack_len >= 4U ? c->connack[3] : 0xFFU;
#endif
}

MQTTStatus_t iotc_mqtt_conn_finish(iotc_t *c, bool *session_present)
{
    iotc_replay_t replay;
    MQTTStatus_t status;
    NetworkContext_t *n = &c->net;

    replay.rx = c->conn.connack;
    replay.rx_len = c->conn.connack_len;
    replay.rx_pos = 0;
    replay.tx_discard = c->conn.connect_len;
    n->replay = &replay;
    iotc_mqttv_server_defaults(&c->mqtt, IOTC_QOS1_SLOTS);   /* this server's limits only, not the last one's */
#if IOTC_MQTT_V311
    status = MQTT_Connect(&c->mqtt, &c->connect_info, c->will, 0U, session_present);
#else
    status = MQTT_Connect(&c->mqtt, &c->connect_info, c->will, 0U, session_present, &c->connect_props, NULL);
#endif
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
    (void)iotc_mqttv_disconnect(ctx);
    n->replay = NULL;
}
