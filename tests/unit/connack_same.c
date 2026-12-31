/* See connack_same.h. MQTT_Connect() is linked only here, on a transport
 * that gives it the server's bytes and keeps its CONNECT. */
#include "connack_same.h"

#include <string.h>

#include "core.h"
#include "fake_pal.h"
#include "mqtt_api.h"
#include "transport.h"

unsigned int connack_same_accepted;

static iotc_pal_t pal;
static iotc_t client;
static iotc_config_t cfg;
static const iotc_will_t will = { "d2c/SX100-000300/status", (const uint8_t *)"offline", 7, 1, true };

static struct {
    MQTTContext_t mqtt;
    MQTTPubAckInfo_t outgoing[IOTC_QOS1_PLACES], incoming[IOTC_QOS1_SLOTS];
    uint8_t buffer[IOTC_MQTT_BUFFER];
    const uint8_t *rx;
    size_t rx_len, rx_pos;
    uint8_t tx[IOTC_TX_QUEUE];
    size_t tx_len;
} ref;

static int32_t ref_recv(NetworkContext_t *n, void *buf, size_t len)
{
    size_t take = ref.rx_len - ref.rx_pos < len ? ref.rx_len - ref.rx_pos : len;

    (void)n;
    if (take != 0U) {
        memcpy(buf, &ref.rx[ref.rx_pos], take);
    }
    ref.rx_pos += take;
    return (int32_t)take;
}

static int32_t ref_send(NetworkContext_t *n, const void *buf, size_t len)
{
    (void)n;
    if (len <= sizeof(ref.tx) - ref.tx_len) {
        memcpy(&ref.tx[ref.tx_len], buf, len);
        ref.tx_len += len;
    }
    return (int32_t)len;
}

static uint32_t ref_time(void)
{
    return pal.now_ms;
}

static bool ref_heard(MQTTContext_t *ctx, MQTTPacketInfo_t *packet, MQTTDeserializedInfo_t *info,
                      MQTTSuccessFailReasonCode_t *reason, MQTTPropBuilder_t *ack, MQTTPropBuilder_t *props)
{
    (void)ctx, (void)packet, (void)info, (void)reason, (void)ack, (void)props;
    return true;
}

static MQTTStatus_t ref_connect(const uint8_t *data, size_t len, bool *present)
{
    iotc_mqttv_server_defaults(&ref.mqtt, IOTC_QOS1_PLACES, IOTC_QOS1_SLOTS);
    /* MQTT_Connect() keeps the last server's if our CONNECT names none. */
    ref.mqtt.connectionProperties.sessionExpiry = cfg.session_expiry_s;
    ref.rx = data;
    ref.rx_len = len;
    ref.rx_pos = 0;
    ref.tx_len = 0;
    return MQTT_Connect(&ref.mqtt, &client.connect_info, client.will, 0U, present, &client.connect_props, NULL);
}

const char *connack_same_init(bool clean_session, uint32_t session_expiry_s, bool with_will)
{
    TransportInterface_t t;
    MQTTFixedBuffer_t b = { ref.buffer, sizeof(ref.buffer) };
    bool present = false;

    fake_pal_init(&pal);
    pal.now_ms = 123456U;
    memset(&cfg, 0, sizeof(cfg));
    cfg.host = "broker.test";
    cfg.port = 8883;
    cfg.client_id = "SX100-000300";
    cfg.keep_alive_s = 60;
    cfg.clean_session = clean_session;
    cfg.session_expiry_s = session_expiry_s;
    cfg.will = with_will ? &will : NULL;
    if (iotc_init(&client, &cfg, &pal) != IOTC_OK) {
        return "iotc_init()";
    }
    client.now_ms = pal.now_ms;
    client.net.open = true;

    memset(&ref, 0, sizeof(ref));
    memset(&t, 0, sizeof(t));
    t.recv = ref_recv;
    t.send = ref_send;
    t.pNetworkContext = &client.net;
    if (MQTT_Init(&ref.mqtt, &t, ref_time, ref_heard, &b) != MQTTSuccess ||
        MQTT_InitStatefulQoS(&ref.mqtt, ref.outgoing, IOTC_QOS1_PLACES, ref.incoming, IOTC_QOS1_SLOTS, NULL, 0) !=
            MQTTSuccess) {
        return "MQTT_Init()";
    }

    pal.send_room = 0;
    if (iotc_mqtt_conn_start(&client) != MQTTSuccess) {
        return "iotc_mqtt_conn_start()";
    }
    (void)ref_connect(NULL, 0, &present);   /* sends CONNECT, and finds no CONNACK */
    if (ref.tx_len == 0U || ref.tx_len != pal.tx_len + client.net.tx_len ||
        memcmp(ref.tx, pal.tx, pal.tx_len) != 0 ||
        memcmp(&ref.tx[pal.tx_len], client.net.tx, client.net.tx_len) != 0) {
        return "the CONNECT sent";
    }
    return NULL;
}

/* Byte for byte, the padding too: only for what was zeroed whole first. */
static bool same_bytes(const void *x, const void *y, size_t len)
{
    return memcmp(x, y, len) == 0;
}

/* A context without what is each one's own: where it keeps things and what
 * it calls. All the rest is compared, so a field that a new coreMQTT adds
 * and MQTT_Connect() sets is found. Both contexts were zeroed whole, so
 * their padding is the same. */
static void common(MQTTContext_t *out, const MQTTContext_t *in)
{
    memcpy(out, in, sizeof(*out));
    out->outgoingPublishRecords = NULL;
    out->incomingPublishRecords = NULL;
    memset(&out->transportInterface, 0, sizeof(out->transportInterface));
    out->networkBuffer.pBuffer = NULL;
    out->getTime = NULL;
    out->appCallback = NULL;
}

/* What the last connection may leave: a PINGREQ unanswered, and a publish
 * each way, which a resumed session keeps and a new one doesn't. */
static void leave(MQTTContext_t *ctx, MQTTPubAckInfo_t *outgoing, MQTTPubAckInfo_t *incoming)
{
    ctx->waitingForPingResp = true;
    ctx->pingReqSendTimeMs = 5U;
    memset(outgoing, 0, IOTC_QOS1_PLACES * sizeof(*outgoing));
    memset(incoming, 0, IOTC_QOS1_SLOTS * sizeof(*incoming));
    outgoing[0].packetId = 7;
    outgoing[0].qos = MQTTQoS1;
    outgoing[0].publishState = MQTTPubAckPending;
    incoming[0].packetId = 9;
    incoming[0].qos = MQTTQoS2;
    incoming[0].publishState = MQTTPubRelPending;
}

const char *connack_same(const uint8_t *data, size_t len)
{
    static MQTTContext_t a, b;
    bool ours_present = false, its_present = false;
    MQTTStatus_t ours, its;
    const char *differs = NULL;

    leave(&client.mqtt, client.outgoing, client.incoming);
    leave(&ref.mqtt, ref.outgoing, ref.incoming);

    pal.rx_len = pal.rx_pos = 0;
    fake_pal_server_sends(&pal, data, len);
    client.net.failed = false;
    memset(&client.conn, 0, sizeof(client.conn));
    ours = iotc_mqtt_conn_read(&client.conn, &client.net);
    if (ours == MQTTNeedMoreBytes) {
        return NULL;   /* it waits, which MQTT_Connect() doesn't */
    }
    if (ours == MQTTSuccess) {
        ours = iotc_mqtt_conn_finish(&client, &ours_present);
    } else if (client.conn.connack_total > sizeof(client.conn.connack)) {
        return NULL;   /* larger than the client takes: refused by the reading, before the parser */
    }
    its = ref_connect(data, len, &its_present);

    if (ours != its) {
        differs = "the status";
    } else if (client.mqtt.connectStatus != ref.mqtt.connectStatus) {
        differs = "connectStatus";
    } else if (ours == MQTTSuccess) {
        connack_same_accepted++;
        common(&a, &client.mqtt);
        common(&b, &ref.mqtt);
        /* The one difference that is meant: coreMQTT takes any keep-alive of
         * the server's, and the client none that is longer than its own, or 0. */
        if (b.keepAliveIntervalSec == 0U || b.keepAliveIntervalSec > cfg.keep_alive_s) {
            b.keepAliveIntervalSec = cfg.keep_alive_s;
        }
        if (ours_present != its_present) {
            differs = "the session present flag";
        } else if (!same_bytes(&a, &b, sizeof(a))) {
            differs = "coreMQTT's context";
        } else if (!same_bytes(client.outgoing, ref.outgoing, sizeof(ref.outgoing)) ||
                   !same_bytes(client.incoming, ref.incoming, sizeof(ref.incoming))) {
            differs = "the records";
        }
    }

    /* The connection is lost. */
    iotc_mqtt_conn_reset(&client.mqtt, &client.net);
    if (ref.mqtt.connectStatus != MQTTNotConnected) {
        /* MQTT_Disconnect() fails, and stays "connected", for a server that
         * takes less than a DISCONNECT. */
        iotc_mqttv_server_defaults(&ref.mqtt, IOTC_QOS1_PLACES, IOTC_QOS1_SLOTS);
        (void)MQTT_Disconnect(&ref.mqtt, NULL, NULL);
    }
    if (differs == NULL && (client.mqtt.connectStatus != MQTTNotConnected || client.mqtt.index != 0U)) {
        differs = "the reset";
    }
    return differs;
}
