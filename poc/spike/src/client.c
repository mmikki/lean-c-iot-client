/*
 * Spike: PoC-2's client (poc/mqtt-event-loop/src/client.c) with TLS. The
 * changes: the TLS handshake state, backoffAlgorithm for the reconnect
 * delays, and waking up for data Mbed TLS holds. See client.h.
 */
#include "client.h"

#include <arpa/inet.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "core_mqtt_config_defaults.h"   /* the keep-alive times */
#include "core_mqtt_state.h"
#include "heap.h"
#include "log.h"

#include <psa/crypto.h>

#define RESOLVE_TIMEOUT_MS 10000U   /* a backstop: c-ares's own tries end sooner */
#define TCP_CONNECT_TIMEOUT_MS 5000U
#define CONNACK_TIMEOUT_MS 5000U
#define TLS_HANDSHAKE_TIMEOUT_MS 10000U
#define BACKOFF_BASE_MS 250U     /* backoffAlgorithm: full jitter, doubling */
#define BACKOFF_MAX_MS 4000U
#define PACKETS_PER_STEP 8U   /* EVT-3 */
/* coreMQTT sends at most one packet per MQTT_ProcessLoop() call: a PUBACK
 * (4 bytes, or with MQTT 5 a reason code and properties, which we never
 * add) or a PINGREQ (2 bytes). */
#define PROCESS_LOOP_TX_ROOM 8U
/* MQTT 5: how long the broker keeps a persistent session after a disconnect. */
#define SESSION_EXPIRY_S 3600U

/* coreMQTT reads the time through a function without a context, and the
 * core reads it only from now_ms (EVT-7): coreMQTT gets the step's time. */
static uint32_t step_now_ms;

static uint32_t get_time(void)
{
    return step_now_ms;
}

#if POC_MQTT5
#define CONNECT_PROPS(c) (&(c)->connect_props)
#else
#define CONNECT_PROPS(c) NULL
#endif

static bool due(uint32_t now, uint32_t at)
{
    return (int32_t) (now - at) >= 0;
}

const char *client_state_name(client_state_t s)
{
    static const char *const names[] = {
        "idle", "resolving", "tcp_connecting", "tls_handshake", "mqtt_connecting", "connected", "backoff",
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
    uint32_t random = 0;
    uint16_t delay = BACKOFF_MAX_MS;

    /* CONN-3: a growing, randomised delay. The random value comes from PSA,
     * the same source as TLS's. */
    (void) psa_generate_random((uint8_t *) &random, sizeof(random));
    (void) BackoffAlgorithm_GetNextBackoff(&c->backoff, random, &delay);
    log_event("conn.lost", "\"reason\":\"%s\",\"state\":\"%s\",\"status\":\"%s\",\"delay_ms\":%u",
              reason, client_state_name(c->state), MQTT_Status_strerror(status), (unsigned) delay);
    /* The slots stay as they are: what was sent is resent after the reconnect. */
    if (c->net.tls_error != 0) {
        log_event("tls.error", "\"ret\":\"-0x%04x\",\"errno\":%d", (unsigned) -c->net.tls_error,
                  c->net.sys_errno);
    }
    resolver_cancel(&c->resolver);
    mqtt_conn_reset(&c->mqtt, &c->net);
    transport_close(&c->net);
    c->server_disconnected = false;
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
#if POC_MQTT5
    uint32_t remaining = 0, size = 0;
    MQTTStatus_t status = MQTT_GetPublishPacketSize(&info, NULL, &remaining, &size,
                                                    c->mqtt.connectionProperties.serverMaxPacketSize);
#else
    size_t remaining = 0, size = 0;
    MQTTStatus_t status = MQTT_GetPublishPacketSize(&info, &remaining, &size);
#endif

    if (status != MQTTSuccess) {
        return status;
    }
    if (transport_tx_room(&c->net) < size) {
        return MQTTNoMemory;
    }
    if (!dup) {
        s->packet_id = MQTT_GetPacketId(&c->mqtt);
    }
#if POC_MQTT5
    status = MQTT_Publish(&c->mqtt, &info, s->packet_id, NULL);
#else
    status = MQTT_Publish(&c->mqtt, &info, s->packet_id);
#endif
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
#if POC_MQTT5
    MQTTStatus_t status = MQTT_Subscribe(&c->mqtt, &sub, 1, packet_id, NULL);
#else
    MQTTStatus_t status = MQTT_Subscribe(&c->mqtt, &sub, 1, packet_id);
#endif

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
     * are ours. coreMQTT 5 can resend them itself, from serialized copies
     * the application stores (MQTT_InitRetransmits); keeping the payload
     * costs less RAM, and works the same with both versions. */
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

/* The reason code of an acknowledgement or DISCONNECT (MQTT 5): 0 is
 * success, 0x80 and above a failure, such as 0x87 "not authorized". MQTT
 * 3.1.1 has none, except in SUBACK. */
static int reason_code(const MQTTDeserializedInfo_t *info, size_t i)
{
#if POC_MQTT5
    if (info->pReasonCode != NULL && i < info->pReasonCode->reasonCodeLength) {
        return info->pReasonCode->reasonCode[i];
    }
#else
    (void) info;
    (void) i;
#endif
    return 0;
}

static void handle_packet(client_t *c, MQTTPacketInfo_t *packet, MQTTDeserializedInfo_t *info,
                          const char *reason_string)
{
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
        int rc = reason_code(info, 0);
        log_event("mqtt.puback", "\"packet_id\":%u,\"seq\":%lu,\"reason_code\":%d,\"reason\":%s",
                  info->packetIdentifier, s != NULL ? (unsigned long) s->seq : 0UL, rc, reason_string);
        if (s != NULL) {
            if (rc >= 0x80) {
                /* The broker refused the message, and says why. Resending
                 * would not help: the application is told. */
                log_event("app.publish_failed", "\"seq\":%lu,\"reason_code\":%d",
                          (unsigned long) s->seq, rc);
            }
            s->used = false;
        }
    } else if (type == MQTT_PACKET_TYPE_SUBACK) {
        int granted;
#if POC_MQTT5
        granted = info->pReasonCode != NULL && info->pReasonCode->reasonCodeLength > 0
                  ? (int) info->pReasonCode->reasonCode[0] : -1;
#else
        uint8_t *codes = NULL;
        size_t n = 0;
        (void) MQTT_GetSubAckStatusCodes(packet, &codes, &n);
        granted = n > 0 ? (int) codes[0] : -1;
#endif
        log_event("mqtt.suback", "\"packet_id\":%u,\"granted\":%d", info->packetIdentifier, granted);
        c->subscribed = granted >= 0 && granted < 0x80;
    } else if (type == MQTT_PACKET_TYPE_PINGRESP) {
        log_event("mqtt.pingresp", NULL);
    } else if (type == 0xE0U) {   /* DISCONNECT from the server: MQTT 5 only */
        log_event("mqtt.server_disconnect", "\"reason_code\":%d,\"reason\":%s",
                  reason_code(info, 0), reason_string);
        c->server_disconnected = true;
    }
}

#if POC_MQTT5
/* The Reason String property, as a JSON string, or null.
 *
 * Workaround for coreMQTT 5.0.2 (docs/upstream-issues.md, UP-3): for an
 * incoming PUBACK, PUBREC, PUBREL, PUBCOMP, SUBACK or DISCONNECT, the
 * property buffer's end (currentIndex) is left at 0, so the getters would
 * see no properties. A copy with its end set is read instead. Every property
 * must be read or skipped (core_mqtt_serializer.h). */
static const char *reason_string_json(const MQTTPropBuilder_t *props, char *out, size_t size)
{
    MQTTPropBuilder_t p;
    size_t index = 0;
    uint8_t type;

    if (props == NULL || props->pBuffer == NULL) {
        return "null";
    }
    p = *props;
    if (p.currentIndex == 0U) {
        p.currentIndex = p.bufferLength;
    }
    while (MQTT_GetNextPropertyType(&p, &index, &type) == MQTTSuccess) {
        if (type == MQTT_REASON_STRING_ID) {
            const char *text;
            size_t len;
            if (MQTTPropGet_ReasonString(&p, &index, &text, &len) != MQTTSuccess) {
                break;
            }
            return log_json_string(out, size, text, len < 64 ? len : 64);
        }
        if (MQTT_SkipNextProperty(&p, &index) != MQTTSuccess) {
            break;
        }
    }
    return "null";
}

/* Returning false would ask coreMQTT to give the packet again on a later
 * MQTT_ProcessLoop(): a way for the application to push back. */
static bool on_packet(MQTTContext_t *ctx, MQTTPacketInfo_t *packet, MQTTDeserializedInfo_t *info,
                      MQTTSuccessFailReasonCode_t *ack_reason, MQTTPropBuilder_t *ack_props,
                      MQTTPropBuilder_t *props)
{
    char reason[160];

    (void) ack_reason;
    (void) ack_props;
    handle_packet(client_of(ctx), packet, info, reason_string_json(props, reason, sizeof(reason)));
    return true;
}
#else
static void on_packet(MQTTContext_t *ctx, MQTTPacketInfo_t *packet, MQTTDeserializedInfo_t *info)
{
    handle_packet(client_of(ctx), packet, info, "null");
}
#endif

/* --- The steps ------------------------------------------------------------ */

/* Every attempt looks the name up again: a cloud service's addresses change. */
static void start_resolve(client_t *c, uint32_t now)
{
    c->stats.connects++;
    heap_mark();   /* the connection's heap peak, from what the client holds idle */
    enter(c, CLIENT_RESOLVING, now, RESOLVE_TIMEOUT_MS);
    resolver_start(&c->resolver, c->cfg.host);
    c->more_work = true;   /* an address, or a lookup done at once */
}

static void start_connect(client_t *c, uint32_t now)
{
    log_event("tcp.connecting", "\"attempt\":%lu", c->stats.connects);
    if (transport_connect(&c->net, &c->resolver.address, c->cfg.port) != 0) {
        lost(c, now, "tcp_socket_failed", MQTTSendFailed);
        return;
    }
    enter(c, CLIENT_TCP_CONNECTING, now, TCP_CONNECT_TIMEOUT_MS);
}

static void step_resolving(client_t *c, uint32_t now, const struct pollfd *fds, size_t nfds)
{
    char address[INET_ADDRSTRLEN];

    if (c->resolver.state == RESOLVER_BUSY) {
        resolver_process(&c->resolver, fds, nfds);
    }
    switch (c->resolver.state) {
    case RESOLVER_BUSY:
        if (due(now, c->deadline_ms)) {
            log_event("dns.failed", "\"name\":\"%s\",\"error\":\"backstop\",\"ms\":%u",
                      c->cfg.host, (unsigned) (now - c->entered_ms));
            lost(c, now, "dns_timeout", MQTTSendFailed);
        }
        return;
    case RESOLVER_FAILED:
        log_event("dns.failed", "\"name\":\"%s\",\"error\":\"%s\",\"ms\":%u", c->cfg.host,
                  resolver_error(c->resolver.status), (unsigned) (now - c->entered_ms));
        lost(c, now, "dns_failed", MQTTSendFailed);
        return;
    case RESOLVER_DONE:
        log_event("dns.resolved", "\"name\":\"%s\",\"address\":\"%s\",\"ms\":%u", c->cfg.host,
                  inet_ntop(AF_INET, &c->resolver.address, address, sizeof(address)),
                  (unsigned) (now - c->entered_ms));
        c->resolver.state = RESOLVER_IDLE;
        start_connect(c, now);
        return;
    case RESOLVER_IDLE:
        return;
    }
}

static void step_tcp_connecting(client_t *c, uint32_t now, short revents)
{
    if (c->net.fd < 0) {
        return;
    }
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
    enter(c, CLIENT_TLS_HANDSHAKE, now, TLS_HANDSHAKE_TIMEOUT_MS);
    c->more_work = true;   /* the ClientHello can go now */
}

/* One Mbed TLS handshake state per step. The steps that cannot be split are
 * the certificate checks, ECDHE and the signature in the token (EVT-4). */
static void step_tls_handshake(client_t *c, uint32_t now)
{
    MQTTStatus_t status;

    transport_hs_t hs = transport_handshake_step(&c->net);

    switch (hs) {
    case TRANSPORT_HS_AGAIN:
    case TRANSPORT_HS_WAIT:
        /* The time limit holds either way: a server that trickles data
         * must not keep the handshake going. */
        if (due(now, c->deadline_ms)) {
            lost(c, now, "tls_handshake_timeout", MQTTRecvFailed);
        } else {
            c->more_work = hs == TRANSPORT_HS_AGAIN;
        }
        return;
    case TRANSPORT_HS_FAILED:
        log_event("tls.handshake_failed", "\"ret\":\"-0x%04x\",\"verify\":%u,\"steps\":%u,\"errno\":%d",
                  (unsigned) -c->net.tls_error, (unsigned) transport_verify_result(&c->net),
                  c->net.handshake_steps, c->net.sys_errno);
        c->net.tls_error = 0;
        lost(c, now, "tls_handshake_failed", MQTTRecvFailed);
        return;
    case TRANSPORT_HS_DONE:
        break;
    }
    log_event("tls.handshake", "\"version\":\"%s\",\"ciphersuite\":\"%s\",\"ms\":%u,\"steps\":%u,"
              "\"signatures\":%u,\"sign_us_last\":%llu,\"wire_tx\":%llu,\"wire_rx\":%llu,\"wire_reads\":%u,\"max_hs_step_us\":%u,\"max_hs_state\":%d,"
              "\"ecc_steps\":%u,\"ecc_step_max_us\":%u,\"busy_us\":%llu,"
              "\"heap_now\":%lu,\"heap_peak\":%lu",
              mbedtls_ssl_get_version(&c->net.ssl), mbedtls_ssl_get_ciphersuite(&c->net.ssl),
              (unsigned) (now - c->entered_ms), c->net.handshake_steps,
              c->identity.p11.sign_count, (unsigned long long) c->identity.p11.sign_us_last,
              (unsigned long long) c->net.wire_tx, (unsigned long long) c->net.wire_rx,
              (unsigned) c->net.wire_reads, (unsigned) c->net.hs_max_us, c->net.hs_max_state,
              c->net.ecc_steps, (unsigned) c->net.ecc_step_max_us, (unsigned long long) c->net.hs_busy_us,
              (unsigned long) heap_stats().now, (unsigned long) heap_stats().peak_mark);
    status = mqtt_conn_start(&c->conn, &c->net, &c->connect_info, CONNECT_PROPS(c));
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
        } else if (transport_rx_pending(&c->net)) {
            c->more_work = true;
        }
        return;
    }
    if (status != MQTTSuccess) {
        lost(c, now, "connack_read_failed", status);
        return;
    }
    status = mqtt_conn_finish(&c->conn, &c->mqtt, &c->net, &c->connect_info, CONNECT_PROPS(c),
                              &session_present);
    log_event("mqtt.connack", "\"status\":\"%s\",\"reason_code\":%u,\"session_present\":%s,"
              "\"ms\":%u,\"bytes\":%lu", MQTT_Status_strerror(status), mqtt_conn_reason_code(&c->conn),
              session_present ? "true" : "false", (unsigned) (now - c->entered_ms),
              (unsigned long) c->conn.connack_len);
    if (status != MQTTSuccess) {
        lost(c, now, "connect_refused", status);
        return;
    }
    enter(c, CLIENT_CONNECTED, now, 0);
    BackoffAlgorithm_InitializeParams(&c->backoff, BACKOFF_BASE_MS, BACKOFF_MAX_MS,
                                      BACKOFF_ALGORITHM_RETRY_FOREVER);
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
        if (c->server_disconnected) {
            lost(c, now, "server_disconnect", status);
            return;
        }
        /* Nothing arrived and nothing is left in coreMQTT's buffer. */
        if (c->net.rx_bytes == rx_before && c->mqtt.index == 0U) {
            break;
        }
    }
    /* At the limit (EVT-3), or with a record that Mbed TLS holds and
     * poll() would not report: run again without waiting. */
    c->more_work = n == PACKETS_PER_STEP || transport_rx_pending(&c->net);

    if (c->cfg.publish_every_ms > 0U && due(now, c->next_publish_ms)) {
        c->next_publish_ms = now + c->cfg.publish_every_ms;
        app_publish(c);
    }
    (void) send_pending(c, now);
}

void client_step(client_t *c, uint32_t now, const struct pollfd *fds, size_t nfds, uint32_t *next_ms)
{
    short revents = nfds > 0U && fds[0].fd >= 0 && fds[0].fd == c->net.fd ? fds[0].revents : 0;
    uint32_t next, at;

    step_now_ms = now;
    c->more_work = false;
    switch (c->state) {
    case CLIENT_IDLE:
        start_resolve(c, now);
        break;
    case CLIENT_RESOLVING:
        step_resolving(c, now, nfds > 0U ? fds + 1 : fds, nfds > 0U ? nfds - 1U : 0U);
        break;
    case CLIENT_TCP_CONNECTING:
        step_tcp_connecting(c, now, revents);
        break;
    case CLIENT_TLS_HANDSHAKE:
        step_tls_handshake(c, now);
        break;
    case CLIENT_MQTT_CONNECTING:
        step_mqtt_connecting(c, now);
        break;
    case CLIENT_CONNECTED:
        step_connected(c, now);
        break;
    case CLIENT_BACKOFF:
        if (due(now, c->deadline_ms)) {
            start_resolve(c, now);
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
        if (c->state == CLIENT_RESOLVING && resolver_next_ms(&c->resolver, now, &at) &&
            (int32_t) (at - next) < 0) {
            next = at;   /* c-ares's next timeout */
        }
    } else {
        next = now;
    }
    if ((int32_t) (next - now) < 0) {
        next = now;
    }
    *next_ms = next;
}

size_t client_poll_fds(const client_t *c, struct pollfd *fds, size_t max)
{
    if (max == 0U) {
        return 0;
    }
    fds[0] = (struct pollfd) { .fd = c->net.fd };
    if (c->net.fd >= 0) {
        if (c->state == CLIENT_TCP_CONNECTING) {
            fds[0].events = POLLOUT;
        } else {
            fds[0].events = POLLIN;
            if (transport_tx_pending(&c->net)) {
                fds[0].events |= POLLOUT;
            }
        }
    }
    if (c->state != CLIENT_RESOLVING) {
        return 1;
    }
    return 1U + resolver_poll_fds(&c->resolver, fds + 1, max - 1U);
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
    c->net.fd = -1;
    if (resolver_init(&c->resolver, &cfg->dns) != 0 ||
        identity_open(&c->identity, &cfg->identity) != 0 ||
        transport_init(&c->net, &c->identity.conf, cfg->server_name, cfg->recv_chunk) != 0) {
        return -1;
    }
    BackoffAlgorithm_InitializeParams(&c->backoff, BACKOFF_BASE_MS, BACKOFF_MAX_MS,
                                      BACKOFF_ALGORITHM_RETRY_FOREVER);
    step_now_ms = now;
    if (MQTT_Init(&c->mqtt, &transport, get_time, on_packet, &buffer) != MQTTSuccess ||
#if POC_MQTT5
        MQTT_InitStatefulQoS(&c->mqtt, c->outgoing, CLIENT_SLOTS, c->incoming,
                             CLIENT_INCOMING_RECORDS, NULL, 0) != MQTTSuccess
#else
        MQTT_InitStatefulQoS(&c->mqtt, c->outgoing, CLIENT_SLOTS, c->incoming,
                             CLIENT_INCOMING_RECORDS) != MQTTSuccess
#endif
        ) {
        return -1;
    }
#if POC_MQTT5
    /* MQTT 5: a persistent session needs a session expiry, or it ends with
     * the connection. The maximum packet size makes the broker drop a
     * message larger than our buffer instead of sending it (MQTT-8).
     * MQTT_Connect() adds the latter itself only when given no properties. */
    if (MQTTPropertyBuilder_Init(&c->connect_props, c->connect_props_buf,
                                 sizeof(c->connect_props_buf)) != MQTTSuccess ||
        MQTTPropAdd_MaxPacketSize(&c->connect_props, (uint32_t) cfg->buffer_size, NULL) != MQTTSuccess ||
        /* coreMQTT 5.0.2 takes a missing Request Problem Information as 0,
         * not 1 as MQTT 5 says (3.1.2.11.7), when CONNECT has other
         * properties. It then rejects any acknowledgement with properties,
         * even an empty list, and drops the connection. So it is set. */
        MQTTPropAdd_RequestProbInfo(&c->connect_props, true, NULL) != MQTTSuccess ||
        (!cfg->clean_session &&
         MQTTPropAdd_SessionExpiry(&c->connect_props, SESSION_EXPIRY_S, NULL) != MQTTSuccess)) {
        return -1;
    }
#endif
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
#if POC_MQTT5
        (void) MQTT_Disconnect(&c->mqtt, NULL, NULL);
#else
        (void) MQTT_Disconnect(&c->mqtt);
#endif
        (void) transport_flush(&c->net);
    }
    resolver_cancel(&c->resolver);
    transport_shutdown(&c->net);
    mbedtls_ssl_free(&c->net.ssl);
    identity_close(&c->identity);
    resolver_free(&c->resolver);
}
