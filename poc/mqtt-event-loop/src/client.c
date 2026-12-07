#include "client.h"

#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "core_mqtt_config_defaults.h"   /* the keep-alive times */
#include "core_mqtt_state.h"
#include "log.h"

#define TCP_CONNECT_TIMEOUT_MS 5000U
#define CONNACK_TIMEOUT_MS 5000U
#define BACKOFF_FIRST_MS 250U
#define BACKOFF_MAX_MS 4000U
#define PACKETS_PER_STEP 8U   /* EVT-3 */
/* coreMQTT sends at most one packet per MQTT_ProcessLoop() call: a PUBACK
 * (4 bytes) or a PINGREQ (2 bytes). */
#define PROCESS_LOOP_TX_ROOM 4U

/* coreMQTT reads the time through a function without a context, and the
 * core reads it only from now_ms (EVT-7): coreMQTT gets the step's time. */
static uint32_t step_now_ms;

static uint32_t get_time(void)
{
    return step_now_ms;
}

static bool due(uint32_t now, uint32_t at)
{
    return (int32_t) (now - at) >= 0;
}

const char *client_state_name(client_state_t s)
{
    static const char *const names[] = {
        "idle", "tcp_connecting", "mqtt_connecting", "connected", "backoff",
    };
    return names[s];
}

static client_t *client_of(MQTTContext_t *ctx)
{
    return (client_t *) (void *) ((char *) ctx - offsetof(client_t, mqtt));
}

static void enter(client_t *c, client_state_t s, uint32_t now, uint32_t limit_ms)
{
    c->state = s;
    c->entered_ms = now;
    c->deadline_ms = now + limit_ms;
}

static void lost(client_t *c, uint32_t now, const char *reason, MQTTStatus_t status)
{
    uint32_t delay = BACKOFF_FIRST_MS << (c->failures < 4U ? c->failures : 4U);

    if (delay > BACKOFF_MAX_MS) {
        delay = BACKOFF_MAX_MS;
    }
    c->failures++;
    log_event("conn.lost", "\"reason\":\"%s\",\"state\":\"%s\",\"status\":\"%s\",\"delay_ms\":%u",
              reason, client_state_name(c->state), MQTT_Status_strerror(status), (unsigned) delay);
    /* The slots stay as they are: what was sent is resent after the reconnect. */
    transport_close(&c->net);
    enter(c, CLIENT_BACKOFF, now, delay);
}

/* --- Outgoing QoS 1 messages --------------------------------------------- */

static client_slot_t *slot_by_packet_id(client_t *c, uint16_t packet_id)
{
    for (size_t i = 0; i < CLIENT_SLOTS; i++) {
        if (c->slots[i].used && c->slots[i].sent && c->slots[i].packet_id == packet_id) {
            return &c->slots[i];
        }
    }
    return NULL;
}

/* Hand a message to coreMQTT, if the transport has room for all of it.
 * Returns MQTTSuccess, MQTTNoMemory (no room yet: try again later), or the
 * error. */
static MQTTStatus_t send_slot(client_t *c, client_slot_t *s, bool dup)
{
    MQTTPublishInfo_t info = {
        .qos = MQTTQoS1, .dup = dup,
        .pTopicName = c->cfg.publish_topic,
        .topicNameLength = (uint16_t) strlen(c->cfg.publish_topic),
        .pPayload = s->payload, .payloadLength = s->payload_len,
    };
    size_t remaining = 0, size = 0;
    MQTTStatus_t status = MQTT_GetPublishPacketSize(&info, &remaining, &size);

    if (status != MQTTSuccess) {
        return status;
    }
    if (transport_tx_room(&c->net) < size) {
        return MQTTNoMemory;
    }
    if (!dup) {
        s->packet_id = MQTT_GetPacketId(&c->mqtt);
    }
    status = MQTT_Publish(&c->mqtt, &info, s->packet_id);
    if (status == MQTTSuccess) {
        s->sent = true;
        log_event("mqtt.publish", "\"seq\":%lu,\"packet_id\":%u,\"dup\":%s",
                  (unsigned long) s->seq, s->packet_id, dup ? "true" : "false");
    }
    return status;
}

/* The application publishes. MQTT-5: with every slot in use, the publish
 * fails at once. */
static void app_publish(client_t *c)
{
    client_slot_t *s = NULL;

    for (size_t i = 0; i < CLIENT_SLOTS && s == NULL; i++) {
        if (!c->slots[i].used) {
            s = &c->slots[i];
        }
    }
    c->seq++;
    if (s == NULL) {
        log_event("app.publish_refused", "\"seq\":%lu,\"reason\":\"no_free_slot\"", (unsigned long) c->seq);
        return;
    }
    memset(s, 0, sizeof(*s));
    s->used = true;
    s->seq = c->seq;
    s->payload_len = (size_t) snprintf(s->payload, sizeof(s->payload), "{\"seq\":%lu}",
                                       (unsigned long) s->seq);
}

/* Send what is not yet sent, as room allows. Returns false on an error. */
static bool send_pending(client_t *c, uint32_t now)
{
    for (size_t i = 0; i < CLIENT_SLOTS; i++) {
        client_slot_t *s = &c->slots[i];
        if (s->used && !s->sent) {
            MQTTStatus_t status = send_slot(c, s, false);
            if (status == MQTTNoMemory) {
                break;
            }
            if (status != MQTTSuccess) {
                lost(c, now, "publish_failed", status);
                return false;
            }
        }
    }
    return true;
}

/* --- After CONNACK: the session (MQTT-6) ----------------------------------- */

static bool subscribe(client_t *c, uint32_t now)
{
    MQTTSubscribeInfo_t sub = {
        .qos = MQTTQoS1, .pTopicFilter = c->cfg.subscribe,
        .topicFilterLength = (uint16_t) strlen(c->cfg.subscribe),
    };
    uint16_t packet_id = MQTT_GetPacketId(&c->mqtt);
    MQTTStatus_t status = MQTT_Subscribe(&c->mqtt, &sub, 1, packet_id);

    if (status != MQTTSuccess) {
        lost(c, now, "subscribe_failed", status);
        return false;
    }
    log_event("mqtt.subscribe", "\"packet_id\":%u,\"filter\":\"%s\"", packet_id, c->cfg.subscribe);
    return true;
}

static void session_resumed(client_t *c, uint32_t now)
{
    MQTTStateCursor_t cursor = MQTT_STATE_CURSOR_INITIALIZER;
    uint16_t packet_id;

    /* coreMQTT kept its records of unacknowledged messages; the payloads
     * are ours. */
    while ((packet_id = MQTT_PublishToResend(&c->mqtt, &cursor)) != MQTT_PACKET_ID_INVALID) {
        client_slot_t *s = slot_by_packet_id(c, packet_id);
        MQTTStatus_t status;
        if (s == NULL) {
            log_event("mqtt.resend_unknown", "\"packet_id\":%u", packet_id);
            continue;
        }
        status = send_slot(c, s, true);
        if (status == MQTTNoMemory) {
            /* A real client would resume this later; the PoC's two slots
             * always fit. */
            lost(c, now, "resend_no_room", status);
            return;
        }
        if (status != MQTTSuccess) {
            lost(c, now, "resend_failed", status);
            return;
        }
        log_event("mqtt.resent", "\"packet_id\":%u,\"seq\":%lu", packet_id, (unsigned long) s->seq);
    }
}

static void session_new(client_t *c, uint32_t now)
{
    /* coreMQTT cleared its records: messages sent on the old session are
     * published again as new ones, at least once. */
    for (size_t i = 0; i < CLIENT_SLOTS; i++) {
        client_slot_t *s = &c->slots[i];
        if (s->used && s->sent) {
            log_event("mqtt.republish", "\"seq\":%lu,\"old_packet_id\":%u",
                      (unsigned long) s->seq, s->packet_id);
            s->sent = false;
        }
    }
    if (subscribe(c, now)) {
        (void) send_pending(c, now);
    }
}

/* --- coreMQTT's callback -------------------------------------------------- */

static void on_packet(MQTTContext_t *ctx, MQTTPacketInfo_t *packet, MQTTDeserializedInfo_t *info)
{
    client_t *c = client_of(ctx);
    uint8_t type = packet->type & 0xF0U;

    c->stats.packets_in++;
    if (type == MQTT_PACKET_TYPE_PUBLISH) {
        const MQTTPublishInfo_t *p = info->pPublishInfo;
        char topic[160], payload[160];
        log_event("mqtt.received", "\"topic\":%s,\"qos\":%d,\"dup\":%s,\"length\":%lu,\"payload\":%s",
                  log_json_string(topic, sizeof(topic), p->pTopicName, p->topicNameLength),
                  (int) p->qos, p->dup ? "true" : "false", (unsigned long) p->payloadLength,
                  log_json_string(payload, sizeof(payload), p->pPayload,
                                  p->payloadLength < 64 ? p->payloadLength : 64));
    } else if (type == MQTT_PACKET_TYPE_PUBACK) {
        client_slot_t *s = slot_by_packet_id(c, info->packetIdentifier);
        log_event("mqtt.puback", "\"packet_id\":%u,\"seq\":%lu", info->packetIdentifier,
                  s != NULL ? (unsigned long) s->seq : 0UL);
        if (s != NULL) {
            s->used = false;
        }
    } else if (type == MQTT_PACKET_TYPE_SUBACK) {
        uint8_t *codes = NULL;
        size_t n = 0;
        (void) MQTT_GetSubAckStatusCodes(packet, &codes, &n);
        log_event("mqtt.suback", "\"packet_id\":%u,\"granted\":%d", info->packetIdentifier,
                  n > 0 ? (int) codes[0] : -1);
        c->subscribed = n > 0 && codes[0] != 0x80U;
    } else if (type == MQTT_PACKET_TYPE_PINGRESP) {
        log_event("mqtt.pingresp", NULL);
    }
}

/* --- The steps ------------------------------------------------------------ */

static void start_connect(client_t *c, uint32_t now)
{
    c->stats.connects++;
    log_event("tcp.connecting", "\"attempt\":%lu", c->stats.connects);
    if (transport_connect(&c->net, c->cfg.host, c->cfg.port) != 0) {
        lost(c, now, "tcp_socket_failed", MQTTSendFailed);
        return;
    }
    enter(c, CLIENT_TCP_CONNECTING, now, TCP_CONNECT_TIMEOUT_MS);
}

static void step_tcp_connecting(client_t *c, uint32_t now, short revents)
{
    MQTTStatus_t status;

    if ((revents & (POLLOUT | POLLERR | POLLHUP)) == 0) {
        if (due(now, c->deadline_ms)) {
            lost(c, now, "tcp_connect_timeout", MQTTSendFailed);
        }
        return;
    }
    if (transport_connected(&c->net) != 0) {
        lost(c, now, "tcp_connect_failed", MQTTSendFailed);
        return;
    }
    log_event("tcp.connected", "\"ms\":%u", (unsigned) (now - c->entered_ms));
    status = mqtt_conn_start(&c->conn, &c->net, &c->connect_info);
    if (status != MQTTSuccess) {
        lost(c, now, "connect_send_failed", status);
        return;
    }
    log_event("mqtt.connect_sent", "\"bytes\":%lu,\"clean_session\":%s",
              (unsigned long) c->conn.connect_len, c->connect_info.cleanSession ? "true" : "false");
    enter(c, CLIENT_MQTT_CONNECTING, now, CONNACK_TIMEOUT_MS);
}

static void step_mqtt_connecting(client_t *c, uint32_t now)
{
    bool session_present = false;
    MQTTStatus_t status = mqtt_conn_read(&c->conn, &c->net);

    if (status == MQTTNeedMoreBytes) {
        if (due(now, c->deadline_ms)) {
            lost(c, now, "connack_timeout", status);
        }
        return;
    }
    if (status != MQTTSuccess) {
        lost(c, now, "connack_read_failed", status);
        return;
    }
    status = mqtt_conn_finish(&c->conn, &c->mqtt, &c->net, &c->connect_info, &session_present);
    log_event("mqtt.connack", "\"status\":\"%s\",\"return_code\":%u,\"session_present\":%s,\"ms\":%u",
              MQTT_Status_strerror(status), c->conn.connack[3], session_present ? "true" : "false",
              (unsigned) (now - c->entered_ms));
    if (status != MQTTSuccess) {
        lost(c, now, "connect_refused", status);
        return;
    }
    enter(c, CLIENT_CONNECTED, now, 0);
    c->failures = 0;
    if (session_present) {
        session_resumed(c, now);
    } else {
        session_new(c, now);
    }
}

static void step_connected(client_t *c, uint32_t now)
{
    unsigned n;

    for (n = 0; n < PACKETS_PER_STEP; n++) {
        uint64_t rx_before = c->net.rx_bytes;
        MQTTStatus_t status;

        if (transport_tx_room(&c->net) < PROCESS_LOOP_TX_ROOM) {
            return;   /* the socket is not taking our data: wait until it does */
        }
        status = MQTT_ProcessLoop(&c->mqtt);
        if (status == MQTTNeedMoreBytes) {
            c->stats.steps_with_partial_packet++;
            break;
        }
        if (status != MQTTSuccess) {
            lost(c, now, "process_loop", status);
            return;
        }
        if (c->state != CLIENT_CONNECTED) {
            return;
        }
        /* Nothing arrived and nothing is left in coreMQTT's buffer. */
        if (c->net.rx_bytes == rx_before && c->mqtt.index == 0U) {
            break;
        }
    }
    c->more_work = n == PACKETS_PER_STEP;

    if (c->cfg.publish_every_ms > 0U && due(now, c->next_publish_ms)) {
        c->next_publish_ms = now + c->cfg.publish_every_ms;
        app_publish(c);
    }
    (void) send_pending(c, now);
}

void client_step(client_t *c, uint32_t now, short revents, uint32_t *next_ms)
{
    uint32_t next;

    step_now_ms = now;
    c->more_work = false;
    switch (c->state) {
    case CLIENT_IDLE:
        start_connect(c, now);
        break;
    case CLIENT_TCP_CONNECTING:
        step_tcp_connecting(c, now, revents);
        break;
    case CLIENT_MQTT_CONNECTING:
        step_mqtt_connecting(c, now);
        break;
    case CLIENT_CONNECTED:
        step_connected(c, now);
        break;
    case CLIENT_BACKOFF:
        if (due(now, c->deadline_ms)) {
            start_connect(c, now);
        }
        break;
    }
    if (c->net.fd >= 0 && c->state != CLIENT_TCP_CONNECTING && transport_flush(&c->net) != 0) {
        lost(c, now, "send_failed", MQTTSendFailed);
    }

    /* The next deadline, wrap-safe (architecture, section 4.1). */
    next = now + 60000U;
    if (c->more_work) {
        next = now;
    } else if (c->state == CLIENT_CONNECTED) {
        uint32_t ka_ms = 1000U * c->mqtt.keepAliveIntervalSec;
        if (ka_ms > PACKET_TX_TIMEOUT_MS) {
            ka_ms = PACKET_TX_TIMEOUT_MS;
        }
        if (c->mqtt.waitingForPingResp) {
            uint32_t t = c->mqtt.pingReqSendTimeMs + MQTT_PINGRESP_TIMEOUT_MS + 1U;
            next = (int32_t) (t - next) < 0 ? t : next;
        } else if (ka_ms > 0U) {
            uint32_t t = c->mqtt.lastPacketTxTime + ka_ms;
            next = (int32_t) (t - next) < 0 ? t : next;
        }
        if (c->cfg.publish_every_ms > 0U && (int32_t) (c->next_publish_ms - next) < 0) {
            next = c->next_publish_ms;
        }
    } else if (c->state != CLIENT_IDLE) {
        next = c->deadline_ms;
    } else {
        next = now;
    }
    if ((int32_t) (next - now) < 0) {
        next = now;
    }
    *next_ms = next;
}

int client_poll_fd(const client_t *c, short *events)
{
    *events = 0;
    if (c->net.fd < 0) {
        return -1;
    }
    if (c->state == CLIENT_TCP_CONNECTING) {
        *events = POLLOUT;
    } else {
        *events = POLLIN;
        if (transport_tx_pending(&c->net)) {
            *events |= POLLOUT;
        }
    }
    return c->net.fd;
}

int client_init(client_t *c, const client_config_t *cfg, uint32_t now)
{
    TransportInterface_t transport = {
        .recv = transport_recv, .send = transport_send, .writev = transport_writev,
        .pNetworkContext = &c->net,
    };
    MQTTFixedBuffer_t buffer = { .pBuffer = c->buffer, .size = cfg->buffer_size };

    memset(c, 0, sizeof(*c));
    c->cfg = *cfg;
    if (cfg->buffer_size == 0U || cfg->buffer_size > sizeof(c->buffer)) {
        return -1;
    }
    transport.pNetworkContext = &c->net;
    transport_init(&c->net, cfg->recv_chunk);
    step_now_ms = now;
    if (MQTT_Init(&c->mqtt, &transport, get_time, on_packet, &buffer) != MQTTSuccess ||
        MQTT_InitStatefulQoS(&c->mqtt, c->outgoing, CLIENT_SLOTS, c->incoming,
                             CLIENT_INCOMING_RECORDS) != MQTTSuccess) {
        return -1;
    }
    c->connect_info = (MQTTConnectInfo_t) {
        .cleanSession = cfg->clean_session,
        .keepAliveSeconds = cfg->keep_alive_s,
        .pClientIdentifier = cfg->client_id,
        .clientIdentifierLength = (uint16_t) strlen(cfg->client_id),
    };
    c->next_publish_ms = now + cfg->publish_every_ms;
    enter(c, CLIENT_IDLE, now, 0);
    return 0;
}

void client_stop(client_t *c, uint32_t now)
{
    step_now_ms = now;
    if (c->state == CLIENT_CONNECTED) {
        (void) MQTT_Disconnect(&c->mqtt);
        (void) transport_flush(&c->net);
    }
    transport_close(&c->net);
}
