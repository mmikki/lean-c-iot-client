/*
 * The connection's states, from idle to connected (architecture, section
 * 4.4; api-design.md, section 12, step 3a). Each step does what the socket
 * and the clock allow now, and never waits (EVT-2). Every connecting state
 * has a time limit (CONN-4), and every failure moves to backoff with a
 * reason (CONN-5).
 *
 * The connected state's work is in session.c. Still to come (3c): the
 * backoff's reset after a stable connection, the refused delay and
 * disconnecting.
 */
#include "core.h"
#include "iotc_time.h"
#include "transport.h"

static void enter(iotc_t *c, iotc_conn_state_t s, iotc_reason_t why, uint32_t limit_ms)
{
    iotc_event_t e;
    iotc_log_field_t f[2];

    c->state = s;
    c->reason = why;
    c->entered_ms = c->now_ms;
    c->deadline_ms = c->now_ms + limit_ms;

    f[0] = iotc_field_str("state", iotc_state_name(s));
    f[1] = iotc_field_str("reason", iotc_reason_name(why));
    iotc_log(c, IOTC_LOG_INFO, "conn.state", f, 2);

    e.type = IOTC_EV_STATE;
    e.u.state.state = s;
    e.u.state.reason = why;
    iotc_emit(c, &e);
}

static uint32_t elapsed(const iotc_t *c)
{
    return c->now_ms - c->entered_ms;
}

/* The attempt failed: close, and wait before the next (CONN-3). */
void iotc_conn_fail(iotc_t *c, iotc_reason_t why, const char *detail)
{
    uint32_t random = 0;
    uint16_t delay = (uint16_t)c->cfg.backoff.max_ms;
    iotc_log_field_t f[5];

    /* Full jitter: a random delay up to a doubling limit. Without a random
     * number the delay is the longest, so devices never retry in step. */
    if (pal_random(c->pal, (uint8_t *)&random, sizeof(random)) == IOTC_OK) {
        (void)BackoffAlgorithm_GetNextBackoff(&c->backoff, random, &delay);
    }
    c->stats.connect_failures++;

    f[0] = iotc_field_str("state", iotc_state_name(c->state));
    f[1] = iotc_field_str("reason", iotc_reason_name(why));
    f[2] = iotc_field_str("detail", detail);
    f[3] = iotc_field_i32("error", c->net.error);
    f[4] = iotc_field_u32("delay_ms", delay);
    iotc_log(c, IOTC_LOG_WARN, "conn.failed", f, 5);

    iotc_mqtt_conn_reset(&c->mqtt, &c->net);
    iotc_transport_close(&c->net);
    c->net.discard = 0;
    iotc_session_lost(c);
    enter(c, IOTC_BACKOFF, why, delay);
}

void iotc_conn_start(iotc_t *c)
{
    c->stats.connects++;
    enter(c, IOTC_RESOLVING, IOTC_REASON_NONE, IOTC_RESOLVE_TIMEOUT_MS);
    if (pal_resolve_start(c->pal, c->cfg.host) != 0) {
        iotc_conn_fail(c, IOTC_REASON_RESOLVE, "start");
        return;
    }
    c->more_work = true;   /* the platform may know the address already */
}

static void step_resolving(iotc_t *c)
{
    int r = pal_resolve_poll(c->pal, &c->address);
    iotc_log_field_t f[2];

    if (r == IOTC_PAL_PENDING) {
        if (iotc_time_reached(c->now_ms, c->deadline_ms)) {
            iotc_conn_fail(c, IOTC_REASON_RESOLVE, "timeout");
        }
        return;
    }
    if (r != 0) {
        iotc_conn_fail(c, IOTC_REASON_RESOLVE, "error");
        return;
    }
    f[0] = iotc_field_str("host", c->cfg.host);
    f[1] = iotc_field_u32("ms", elapsed(c));
    iotc_log(c, IOTC_LOG_INFO, "dns.resolved", f, 2);

    enter(c, IOTC_TCP_CONNECTING, IOTC_REASON_NONE, IOTC_TCP_TIMEOUT_MS);
    if (iotc_transport_connect(&c->net, &c->address, c->cfg.port) != 0) {
        iotc_conn_fail(c, IOTC_REASON_TCP, "socket");
        return;
    }
    c->more_work = true;   /* a connection to a local address may be done at once */
}

static void step_tcp_connecting(iotc_t *c)
{
    int r = iotc_transport_connect_poll(&c->net);
    iotc_log_field_t f[1];

    if (r == IOTC_PAL_PENDING) {
        if (iotc_time_reached(c->now_ms, c->deadline_ms)) {
            iotc_conn_fail(c, IOTC_REASON_TCP, "timeout");
        }
        return;
    }
    if (r != 0) {
        iotc_conn_fail(c, IOTC_REASON_TCP, "error");
        return;
    }
    f[0] = iotc_field_u32("ms", elapsed(c));
    iotc_log(c, IOTC_LOG_INFO, "tcp.connected", f, 1);
    enter(c, IOTC_TLS_HANDSHAKE, IOTC_REASON_NONE, IOTC_TLS_TIMEOUT_MS);
    c->more_work = true;   /* the first handshake message can go now */
}

static void send_connect(iotc_t *c)
{
    MQTTStatus_t status = iotc_mqtt_conn_start(&c->conn, &c->mqtt, &c->net, &c->connect_info,
                                               &c->connect_props);
    iotc_log_field_t f[2];

    if (status != MQTTSuccess) {
        iotc_conn_fail(c, IOTC_REASON_LOST, MQTT_Status_strerror(status));
        return;
    }
    f[0] = iotc_field_u32("bytes", (uint32_t)c->conn.connect_len);
    f[1] = iotc_field_bool("clean_session", c->connect_info.cleanSession);
    iotc_log(c, IOTC_LOG_INFO, "mqtt.connect_sent", f, 2);
    enter(c, IOTC_MQTT_CONNECTING, IOTC_REASON_NONE, IOTC_CONNACK_TIMEOUT_MS);
}

static void step_tls_handshake(iotc_t *c)
{
    iotc_hs_t hs = iotc_transport_handshake_step(&c->net);

    switch (hs) {
    case IOTC_HS_DONE:
        send_connect(c);
        return;
    case IOTC_HS_FAILED:
        iotc_conn_fail(c, IOTC_REASON_TLS, "handshake");
        return;
    case IOTC_HS_AGAIN:
    case IOTC_HS_WAIT:
        /* The limit holds either way: a server that trickles data must not
         * keep the handshake going. */
        if (iotc_time_reached(c->now_ms, c->deadline_ms)) {
            iotc_conn_fail(c, IOTC_REASON_TLS, "timeout");
        } else {
            c->more_work = hs == IOTC_HS_AGAIN;
        }
        return;
    }
}

static void connected(iotc_t *c, bool session_present)
{
    iotc_event_t e;

    /* coreMQTT sets this only in MQTT_ProcessLoop(): without it, the first
     * loop after a reconnect may send a needless PINGREQ
     * (docs/upstream-issues.md, UP-9). */
    c->mqtt.lastPacketRxTime = c->now_ms;
    enter(c, IOTC_CONNECTED, IOTC_REASON_NONE, 0);
    e.type = IOTC_EV_CONNECTED;
    e.u.connected.session_present = session_present;
    e.u.connected.max_packet = c->mqtt.connectionProperties.serverMaxPacketSize;
    iotc_emit(c, &e);
}

static void step_mqtt_connecting(iotc_t *c)
{
    bool session_present = false;
    MQTTStatus_t status = iotc_mqtt_conn_read(&c->conn, &c->net);
    iotc_log_field_t f[5];

    if (status == MQTTNeedMoreBytes) {
        if (iotc_time_reached(c->now_ms, c->deadline_ms)) {
            iotc_conn_fail(c, IOTC_REASON_CONNACK_TIMEOUT, "timeout");
        } else if (iotc_transport_rx_pending(&c->net)) {
            c->more_work = true;
        }
        return;
    }
    if (status != MQTTSuccess) {
        iotc_conn_fail(c, IOTC_REASON_LOST, MQTT_Status_strerror(status));
        return;
    }
    status = iotc_mqtt_conn_finish(&c->conn, &c->mqtt, &c->net, &c->connect_info, &c->connect_props,
                                   &session_present);
    f[0] = iotc_field_str("status", MQTT_Status_strerror(status));
    f[1] = iotc_field_u32("reason_code", iotc_mqtt_conn_reason_code(&c->conn));
    f[2] = iotc_field_bool("session_present", session_present);
    f[3] = iotc_field_u32("ms", elapsed(c));
    f[4] = iotc_field_u32("bytes", (uint32_t)c->conn.connack_len);
    iotc_log(c, status == MQTTSuccess ? IOTC_LOG_INFO : IOTC_LOG_WARN, "mqtt.connack", f, 5);
    if (status == MQTTServerRefused) {
        iotc_conn_fail(c, IOTC_REASON_CONNACK_REFUSED, "refused");
        return;
    }
    if (status != MQTTSuccess) {
        iotc_conn_fail(c, IOTC_REASON_LOST, MQTT_Status_strerror(status));
        return;
    }
    connected(c, session_present);
}

/* Give the socket what is queued, in every state with a connection. */
static bool flush(iotc_t *c)
{
    switch (c->state) {
    case IOTC_TLS_HANDSHAKE:
    case IOTC_MQTT_CONNECTING:
    case IOTC_CONNECTED:
    case IOTC_DISCONNECTING:
        if (iotc_transport_tx_pending(&c->net) && iotc_transport_flush(&c->net) != 0) {
            iotc_conn_fail(c, IOTC_REASON_LOST, "send");
            return false;
        }
        break;
    case IOTC_IDLE:
    case IOTC_RESOLVING:
    case IOTC_TCP_CONNECTING:
    case IOTC_BACKOFF:
        break;
    }
    return true;
}

void iotc_conn_step(iotc_t *c)
{
    if (!flush(c)) {
        return;
    }
    switch (c->state) {
    case IOTC_RESOLVING:
        step_resolving(c);
        return;
    case IOTC_TCP_CONNECTING:
        step_tcp_connecting(c);
        return;
    case IOTC_TLS_HANDSHAKE:
        step_tls_handshake(c);
        return;
    case IOTC_MQTT_CONNECTING:
        step_mqtt_connecting(c);
        return;
    case IOTC_BACKOFF:
        if (iotc_time_reached(c->now_ms, c->deadline_ms)) {
            iotc_conn_start(c);
        }
        return;
    case IOTC_CONNECTED:
        iotc_session_step(c);
        return;
    case IOTC_IDLE:
    case IOTC_DISCONNECTING:
        return;
    }
}

bool iotc_conn_deadline(const iotc_t *c, uint32_t *deadline_ms)
{
    switch (c->state) {
    case IOTC_RESOLVING:
    case IOTC_TCP_CONNECTING:
    case IOTC_TLS_HANDSHAKE:
    case IOTC_MQTT_CONNECTING:
    case IOTC_BACKOFF:
        *deadline_ms = c->deadline_ms;
        return true;
    case IOTC_CONNECTED:
        return iotc_session_deadline(c, deadline_ms);
    case IOTC_IDLE:
    case IOTC_DISCONNECTING:
        break;
    }
    return false;
}
