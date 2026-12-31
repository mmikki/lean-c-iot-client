/*
 * CONNECT and CONNACK as steps of the state machine (D-14). core.h explains
 * the split. With MQTT 5, coreMQTT's serializer and its parser of CONNACK
 * are used, but not MQTT_Connect(), and its context is set here as
 * MQTT_Connect() and MQTT_Disconnect() of coreMQTT 5.0.2 do. With MQTT
 * 3.1.1, MQTT_Connect() runs on a replay (PoC-2).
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

void iotc_mqtt_drop_read(NetworkContext_t *n, const uint8_t *b, size_t len)
{
    /* The topic's length in two bytes, the topic, and the ID in two. */
    for (size_t i = 0; n->drop_ack && i < len && n->drop_pos < (uint32_t)n->drop_topic + 4U; i++) {
        if (n->drop_pos < 2U) {
            n->drop_topic = (uint16_t)((n->drop_topic << 8) | b[i]);
        } else if (n->drop_pos >= (uint32_t)n->drop_topic + 2U) {
            n->drop_id = (uint16_t)((n->drop_id << 8) | b[i]);
        }
        n->drop_pos++;
    }
}

/* All of the packet is dropped. The server keeps a QoS 1 message until its
 * PUBACK, and counts it among those it may have under way, so it gets one:
 * before any later packet's, as MQTT asks (4.6.0-2). A packet that ended
 * before its ID, or had 0, wasn't a message. */
static bool ack_dropped(NetworkContext_t *n)
{
    const uint8_t puback[] = {
        MQTT_PACKET_TYPE_PUBACK, IOTC_MQTT_V311 ? 2U : 3U, (uint8_t)(n->drop_id >> 8), (uint8_t)n->drop_id,
#if !IOTC_MQTT_V311
        0x83U,   /* Implementation specific error: valid, and not accepted (3.4.2.1) */
#endif
    };
    TransportOutVector_t v = { puback, sizeof(puback) };
    bool whole = n->drop_pos == (uint32_t)n->drop_topic + 4U && n->drop_id != 0U;

    n->drop_ack = false;
    return !whole || iotc_transport_writev(n, &v, 1) == (int32_t)sizeof(puback);
}

/* Connected: drop the rest of a packet too large for the buffer (MQTT-8),
 * then read no more than the send queue can answer (core.h). */
static int32_t recv_live(NetworkContext_t *n, uint8_t *buf, size_t len)
{
    size_t room;
    size_t cap;
    int32_t got;

    while (n->discard != 0U && len != 0U) {
        got = iotc_transport_recv(n, buf, len < n->discard ? len : n->discard);
        if (got <= 0) {
            return got;
        }
        iotc_mqtt_drop_read(n, buf, (size_t)got);
        n->discard -= (uint32_t)got;
        n->rx_bytes += (uint32_t)got;
    }
    room = iotc_transport_tx_room(n);
    if (n->discard == 0U && n->drop_ack) {
        if (room < IOTC_ACK_ROOM) {
            return 0;   /* once the socket has taken some of the queue */
        }
        if (!ack_dropped(n)) {
            return -1;
        }
        room = iotc_transport_tx_room(n);
    }
    cap = room > IOTC_ACK_ROOM ? 2U * (room - IOTC_ACK_ROOM) : 0U;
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
#if IOTC_MQTT_V311
    iotc_replay_t *r = n->replay;
    size_t take;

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
    if (r == NULL) {
        return recv_live(n, buf, len);
    }
    /* MQTT_Connect() reads only the CONNACK already received. */
    take = r->rx_len - r->rx_pos < len ? r->rx_len - r->rx_pos : len;
    memcpy(buf, &r->rx[r->rx_pos], take);
    r->rx_pos += take;
    return (int32_t)take;
#else
    return recv_live(n, buf, len);
#endif
}

int32_t iotc_mqtt_writev(NetworkContext_t *n, TransportOutVector_t *v, size_t count)
{
#if IOTC_MQTT_V311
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
#else
    return iotc_transport_writev(n, v, count);
#endif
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

#if IOTC_MQTT_V311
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
    status = MQTT_Connect(&c->mqtt, &c->connect_info, c->will, 0U, session_present);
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
#else
/* What the CONNACK is read against, and changes: what our CONNECT asked for,
 * and MQTT's defaults for what the CONNACK leaves out. Set for each
 * connection, as a server's limits end with it. */
static void connection_properties(iotc_t *c)
{
    MQTTConnectionProperties_t *p = &c->mqtt.connectionProperties;

    iotc_mqttv_server_defaults(&c->mqtt, IOTC_QOS1_PLACES, IOTC_QOS1_SLOTS);
    p->maxPacketSize = IOTC_MQTT_BUFFER;      /* client.c's connect_properties() */
    p->requestProblemInfo = true;
    p->sessionExpiry = c->cfg.session_expiry_s;
    p->serverKeepAlive = c->connect_info.keepAliveSeconds;
}

#if IOTC_CONNACK_MAX > 129
#error "a CONNACK's length would take more than the one byte read below"
#endif

/* The keep-alive to use, in seconds: the server's if it is shorter than
 * ours, never a longer one, or its 0, which is none. How soon a dead
 * connection is found is the device's to say (CONN-2), and MQTT 5 allows a
 * PINGREQ at any time (3.1.2.10). Ours is 0 if the application wants none:
 * then the server's. */
static uint16_t keep_alive(uint16_t ours, uint16_t servers)
{
    return ours != 0U && (servers == 0U || servers > ours) ? ours : servers;
}

MQTTStatus_t iotc_mqtt_conn_finish(iotc_t *c, bool *session_present)
{
    MQTTContext_t *ctx = &c->mqtt;
    MQTTPacketInfo_t packet;
    MQTTDeserializedInfo_t info;
    MQTTPropBuilder_t props;
    MQTTStatus_t status;

    *session_present = false;
    connection_properties(c);
    if ((c->conn.connack[1] & 0x80U) != 0U) {
        /* A length longer than it needs (MQTT 5, 1.5.5). Taken as one byte,
         * it would have the parser read past the CONNACK. */
        return MQTTBadResponse;
    }
    memset(&packet, 0, sizeof(packet));
    packet.type = c->conn.connack[0];
    packet.pRemainingData = &c->conn.connack[2];
    packet.remainingLength = c->conn.connack[1];   /* all of it is in: iotc_mqtt_conn_read() */
    memset(&props, 0, sizeof(props));
    status = MQTT_DeserializeConnAck(&packet, session_present, &props, &ctx->connectionProperties);
    if (status == MQTTSuccess && c->connect_info.cleanSession && *session_present) {
        status = MQTTBadResponse;             /* a session we asked the server to forget */
    }
    if (status == MQTTSuccess || status == MQTTServerRefused) {
        memset(&info, 0, sizeof(info));
        info.deserializationResult = status;
        (void)iotc_session_on_packet(ctx, &packet, &info, NULL, NULL, &props);
    }
    if (status != MQTTSuccess) {
        return status;
    }

    /* The server takes no more unacknowledged publishes than it says. */
    if (ctx->connectionProperties.serverReceiveMax < ctx->outgoingPublishRecordMaxCount) {
        ctx->outgoingPublishRecordMaxCount = ctx->connectionProperties.serverReceiveMax;
    }
    ctx->index = 0;
    if (!*session_present) {
        memset(c->outgoing, 0, sizeof(c->outgoing));
        memset(c->incoming, 0, sizeof(c->incoming));
    }
    /* A resumed session's PUBRELs would be sent again here: there are none,
     * as iotc_publish() refuses QoS 2. If it ever takes it, send them here.
     * session.c sends its publishes again. */
    ctx->keepAliveIntervalSec = keep_alive(c->connect_info.keepAliveSeconds, ctx->connectionProperties.serverKeepAlive);
    ctx->waitingForPingResp = false;
    ctx->pingReqSendTimeMs = 0U;
    ctx->lastPacketTxTime = c->now_ms;
    ctx->connectStatus = MQTTConnected;
    return MQTTSuccess;
}

void iotc_mqtt_conn_reset(MQTTContext_t *ctx, NetworkContext_t *n)
{
    (void)n;
    if (ctx->connectStatus == MQTTNotConnected) {
        return;
    }
    ctx->connectStatus = MQTTNotConnected;
    ctx->index = 0;
    memset(ctx->networkBuffer.pBuffer, 0, ctx->networkBuffer.size);   /* the last messages don't stay */
}
#endif
