/*
 * The connection's states, from idle to connected (architecture, section
 * 4.4; api-design.md, section 12, step 3a). Each step does what the socket
 * and the clock allow now, and never waits (EVT-2). Every connecting state
 * has a time limit (CONN-4), and every failure moves to backoff with a
 * reason (CONN-5).
 *
 * The connected state's work is in session.c.
 *
 * Every end of an attempt or a connection goes through end(): it counts
 * the time connected, closes, tells the session, and reports
 * IOTC_EV_DISCONNECTED with the server's reason and the delay before the
 * next attempt (CONN-5, MQTT-1). The delay grows with jitter, and starts
 * again from its base after a stable connection (CONN-3). After a refusal
 * that retrying won't fix, it is the refused delay (CONN-9), and with MQTT
 * 3.1.1 after a connection closed soon after CONNACK, again (R-17).
 */
#include <string.h>

#include "core.h"
#include "mqtt_api.h"
#include "iotc_time.h"
#include "transport.h"

static void enter(iotc_t *c, iotc_conn_state_t s, iotc_reason_t why, uint32_t limit_ms)
{
    iotc_event_t e;

    c->state = s;
    c->reason = why;
    c->entered_ms = c->now_ms;
    c->deadline_ms = c->now_ms + limit_ms;

    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[2] = {
            IOTC_F_NAME(IOTC_KEY_STATE, (uint32_t)s),
            IOTC_F_NAME(IOTC_KEY_REASON, (uint32_t)why),
        };

        iotc_log(c, IOTC_LOG_INFO, IOTC_LOG_CONN_STATE, f, 2);
    }

    memset(&e, 0, sizeof(e));
    e.type = IOTC_EV_STATE;
    e.u.state.state = s;
    e.u.state.reason = why;
    iotc_emit(c, &e);
}

static uint32_t elapsed(const iotc_t *c)
{
    return c->now_ms - c->entered_ms;
}

/* MQTT 5's reason codes after which trying again soon may work: the server
 * is busy, moving or going down, the reason is unknown, or an administrator
 * ended the connection, as a cloud does when it holds or releases a device
 * (a kick: if it deauthorized the device, the next CONNACK says so; cloud
 * guide, section 5). Any other
 * failure (0x80 and above) is the device's: not authorized, banned, a bad
 * client ID or packet, a session taken over by another connection with
 * the same identity, or too many connections. Retrying at once only costs
 * the cloud (CONN-9, CLOUD-6). */
bool iotc_retry_helps(uint8_t code)
{
    switch (code) {
    case 0x80:   /* unspecified error */
    case 0x88:   /* server unavailable */
    case 0x89:   /* server busy */
    case 0x8B:   /* server shutting down */
    case 0x8D:   /* keep alive timeout */
    case 0x98:   /* administrative action */
    case 0x9C:   /* use another server: never followed (CONN-11) */
    case 0x9D:   /* server moved: never followed (CONN-11) */
        return true;
    default:
        return code < 0x80U;
    }
}

void iotc_conn_refused(iotc_t *c)
{
    c->refused = true;
    c->refused_at_ms = c->now_ms;
}

/* Count the connection into the statistics, up to now, and from now on
 * again: iotc_stats() adds what has come since. */
static void count_connected(iotc_t *c)
{
    c->connected_ms += c->now_ms - c->up_ms;
    c->stats.connected_s += c->connected_ms / 1000U;
    c->connected_ms %= 1000U;
    c->up_ms = c->now_ms;
}

/* After a refusal (CONN-10): a limit from refused_ms, doubled for each
 * refusal in a row before this one, up to refused_max_ms; the delay drawn
 * between half the limit and the limit. The half keeps the device from
 * trying again soon; the spread breaks up devices refused together.
 * Without a random number, the limit. */
static uint32_t refused_delay(iotc_t *c)
{
    const iotc_backoff_t *b = &c->cfg.backoff;
    uint32_t limit = b->refused_ms;
    uint32_t random = 0;

    for (unsigned int i = 1U; i < c->refusals && limit < b->refused_max_ms; i++) {
        limit = limit > b->refused_max_ms / 2U ? b->refused_max_ms : limit * 2U;
    }
    if (pal_random(c->pal, (uint8_t *)&random, sizeof(random)) == IOTC_OK) {
        limit -= random % (limit / 2U + 1U);
    }
    return limit;
}

/* The delay before the next attempt; *refusal, whether it is a refusal's. */
static uint32_t next_delay(iotc_t *c, bool stable, bool *refusal)
{
    uint32_t random = 0;
    uint32_t delay = c->cfg.backoff.max_ms;

    *refusal = false;
    if (stable) {
        c->backoff_limit = c->cfg.backoff.base_ms;
        c->refusals = 0;   /* an accepted connection ends a run of refusals */
    }
    /* A refusal counts while the connection after it isn't yet stable: a
     * disconnect that follows one (CONN-9). */
    if (c->refused) {
        c->refused = false;
        if (!iotc_time_reached(c->now_ms, c->refused_at_ms + c->cfg.backoff.stable_ms)) {
            if (c->refusals < UINT8_MAX) {
                c->refusals++;
            }
            *refusal = true;
            return refused_delay(c);
        }
    }
    /* Full jitter (CONN-3): a random delay from 0 to a limit that starts at
     * the base and doubles, up to the maximum; backoffAlgorithm's rule, in
     * 32 bits, so the maximum may be minutes. Without a random number the
     * delay is the longest, so devices never retry in step. */
    if (pal_random(c->pal, (uint8_t *)&random, sizeof(random)) == IOTC_OK) {
        delay = random % (c->backoff_limit + 1U);
        c->backoff_limit = c->backoff_limit < c->cfg.backoff.max_ms / 2U ? c->backoff_limit * 2U
                                                                          : c->cfg.backoff.max_ms;
    }
    return delay;
}

/* MQTT 3.1.1 (R-17): a connection lost soon after CONNACK, again and
 * again, is a refusal the server can't name, as when a clone takes the
 * session or a policy breach closes it. Counted in a row: a connection
 * that lasted, or the application's end, starts the count again. MQTT 5's
 * server says why it closes (CONN-9). */
#if IOTC_MQTT_V311
static void count_early_close(iotc_t *c, iotc_reason_t why, bool was_connected, iotc_detail_t *detail)
{
    bool early = IOTC_EARLY_CLOSES > 0 && was_connected && why == IOTC_REASON_LOST &&
                 !c->up_long && c->now_ms - c->up_ms < (uint32_t)IOTC_EARLY_CLOSE_MS;

    if (!early) {
        if (was_connected || why == IOTC_REASON_APP) {
            c->early_closes = 0;
        }
        return;
    }
    if (c->early_closes < UINT8_MAX) {
        c->early_closes++;
    }
    if (c->early_closes >= (uint8_t)IOTC_EARLY_CLOSES) {
        iotc_conn_refused(c);
        *detail = IOTC_DETAIL_EARLY_CLOSE;
    }
}
#endif

/* The attempt or the connection ended: close, tell the session and the
 * application, and move to backoff, or to idle when the application asked. */
static void end(iotc_t *c, iotc_reason_t why, iotc_detail_t detail, MQTTStatus_t status)
{
    bool was_connected = c->state == IOTC_CONNECTED || c->state == IOTC_DISCONNECTING;
    bool stable = was_connected && (c->up_long || c->now_ms - c->up_ms >= c->cfg.backoff.stable_ms);
    uint32_t delay;
    bool refusal = false;
    iotc_event_t e;

    if (why == IOTC_REASON_TLS_REFUSED) {
        iotc_conn_refused(c);   /* the server's word on the device's certificate (CONN-10) */
    }
#if IOTC_MQTT_V311
    count_early_close(c, why, was_connected, &detail);
#endif
    delay = why == IOTC_REASON_APP ? 0U : next_delay(c, stable, &refusal);

    if (c->state != IOTC_BACKOFF) {   /* between two attempts, iotc_disconnect() ends none */
        c->stats.ended[why]++;
    }
    if (was_connected) {
        count_connected(c);
    } else if (why != IOTC_REASON_APP) {
        c->stats.connect_failures++;
    }
    if (IOTC_LOG_ON(why == IOTC_REASON_APP ? IOTC_LOG_INFO : IOTC_LOG_WARN)) {
        const iotc_log_field_t f[9] = {
            IOTC_F_NAME(IOTC_KEY_STATE, (uint32_t)c->state),
            IOTC_F_NAME(IOTC_KEY_REASON, (uint32_t)why),
            IOTC_F_NAME(IOTC_KEY_DETAIL, (uint32_t)detail),
            IOTC_F_NAME(IOTC_KEY_STATUS, (uint32_t)status),
            IOTC_F_I32(IOTC_KEY_ERROR, c->net.error),
            IOTC_F_U32(IOTC_KEY_DELAY_MS, delay),
            IOTC_F_U32(IOTC_KEY_REASON_CODE, c->server.code),
            IOTC_F_BOOL(IOTC_KEY_STABLE, stable),
            IOTC_F_U32(IOTC_KEY_REFUSALS, refusal ? c->refusals : 0U),
        };

        iotc_log(c, why == IOTC_REASON_APP ? IOTC_LOG_INFO : IOTC_LOG_WARN,
                 why == IOTC_REASON_APP ? IOTC_LOG_CONN_CLOSED : IOTC_LOG_CONN_FAILED, f, 9);
    }

    iotc_mqtt_conn_reset(&c->mqtt, &c->net);
    if (why == IOTC_REASON_APP) {
        iotc_transport_shutdown(&c->net);
    } else {
        iotc_transport_close(&c->net);
    }
    c->net.discard = 0;
    c->net.drop_ack = false;
    c->disconnect_sent = false;
    iotc_session_lost(c);
    if (was_connected) {
        iotc_modules_disconnected(c);
    }

    memset(&e, 0, sizeof(e));
    e.type = IOTC_EV_DISCONNECTED;
    e.u.disconnected.reason = why;
    e.u.disconnected.server = c->server;
    e.u.disconnected.tls_error = c->net.error;
    e.u.disconnected.retry_in_ms = delay;
    iotc_emit(c, &e);
    memset(&c->server, 0, sizeof(c->server));

    if (why == IOTC_REASON_APP) {
        /* A new start: the next connect tries at once. */
        c->backoff_limit = c->cfg.backoff.base_ms;
        enter(c, IOTC_IDLE, why, 0);
    } else {
        enter(c, IOTC_BACKOFF, why, delay);
    }
}

void iotc_conn_fail(iotc_t *c, iotc_reason_t why, iotc_detail_t detail)
{
    end(c, why, detail, MQTTSuccess);
}

void iotc_conn_fail_mqtt(iotc_t *c, MQTTStatus_t status)
{
    /* A fatal alert is the server's word, not a lost connection. With TLS
     * 1.3 a server checks the client's certificate after the handshake, so
     * a refused IDevID shows here, while waiting for CONNACK (spike,
     * finding 2). */
    iotc_reason_t why = iotc_transport_reason(&c->net);

    if (why != IOTC_REASON_TLS_ALERT && why != IOTC_REASON_TLS_REFUSED && why != IOTC_REASON_TLS_MEMORY &&
        why != IOTC_REASON_TLS_RECORD) {
        why = IOTC_REASON_LOST;
    }
    end(c, why, IOTC_DETAIL_MQTT, status);
}

void iotc_conn_server_reason(iotc_t *c, const iotc_server_reason_t *r)
{
    size_t len = r->string_len < sizeof(c->server_string) ? r->string_len : sizeof(c->server_string);

    c->server.code = r->code;
    c->server.string = NULL;
    c->server.string_len = 0;
    if (r->string != NULL && len != 0U) {
        memcpy(c->server_string, r->string, len);
        c->server.string = c->server_string;
        c->server.string_len = (uint16_t)len;
    }
}

/* iotc_disconnect(): from a connection, send DISCONNECT first (CONN-6). */
void iotc_conn_disconnect(iotc_t *c)
{
    switch (c->state) {
    case IOTC_CONNECTED:
        enter(c, IOTC_DISCONNECTING, IOTC_REASON_APP, IOTC_DISCONNECT_TIMEOUT_MS);
        c->more_work = true;
        return;
    case IOTC_IDLE:
    case IOTC_DISCONNECTING:
        return;
    case IOTC_RESOLVING:
    case IOTC_TCP_CONNECTING:
    case IOTC_TLS_HANDSHAKE:
    case IOTC_MQTT_CONNECTING:
    case IOTC_BACKOFF:
        end(c, IOTC_REASON_APP, IOTC_DETAIL_APP, MQTTSuccess);
        return;
    }
}

static void step_disconnecting(iotc_t *c)
{
    if (!c->disconnect_sent && iotc_transport_tx_room(&c->net) >= IOTC_ACK_ROOM) {
        /* MQTT_Disconnect() sends DISCONNECT with "normal disconnection" and
         * marks coreMQTT not connected. A failure only means it can't go:
         * close anyway. */
        (void)iotc_mqttv_disconnect(&c->mqtt);
        c->disconnect_sent = true;
    }
    if ((c->disconnect_sent && !iotc_transport_tx_pending(&c->net)) || c->net.failed ||
        iotc_time_reached(c->now_ms, c->deadline_ms)) {
        end(c, IOTC_REASON_APP, c->disconnect_sent ? IOTC_DETAIL_DISCONNECT : IOTC_DETAIL_TIMEOUT, MQTTSuccess);
    }
}

void iotc_conn_start(iotc_t *c)
{
    /* Settings for the next connection (iotc_module_set_mqtt(), CFG-3). */
    if (c->next_set) {
        c->next_set = false;
        c->cfg.keep_alive_s = c->next_keep_alive_s;
        c->connect_info.keepAliveSeconds = c->next_keep_alive_s;
        c->cfg.backoff = c->next_backoff;
        c->backoff_limit = c->cfg.backoff.base_ms;
    }
    c->stats.connects++;
    enter(c, IOTC_RESOLVING, IOTC_REASON_NONE, IOTC_RESOLVE_TIMEOUT_MS);
    if (pal_resolve_start(c->pal, c->cfg.host) != 0) {
        iotc_conn_fail(c, IOTC_REASON_RESOLVE, IOTC_DETAIL_START);
        return;
    }
    c->more_work = true;   /* the platform may know the address already */
}

static void step_resolving(iotc_t *c)
{
    int r = pal_resolve_poll(c->pal, &c->address);

    if (r == IOTC_PAL_PENDING) {
        if (iotc_time_reached(c->now_ms, c->deadline_ms)) {
            iotc_conn_fail(c, IOTC_REASON_RESOLVE, IOTC_DETAIL_TIMEOUT);
        }
        return;
    }
    if (r != 0) {
        iotc_conn_fail(c, IOTC_REASON_RESOLVE, IOTC_DETAIL_ERROR);
        return;
    }
    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[2] = {
            IOTC_F_STR(IOTC_KEY_HOST, c->cfg.host),
            IOTC_F_U32(IOTC_KEY_MS, elapsed(c)),
        };

        iotc_log(c, IOTC_LOG_INFO, IOTC_LOG_DNS_RESOLVED, f, 2);
    }

    enter(c, IOTC_TCP_CONNECTING, IOTC_REASON_NONE, IOTC_TCP_TIMEOUT_MS);
    if (iotc_transport_connect(&c->net, &c->address, c->cfg.port) != 0) {
        iotc_conn_fail(c, IOTC_REASON_TCP, IOTC_DETAIL_SOCKET);
        return;
    }
    c->more_work = true;   /* a connection to a local address may be done at once */
}

static void step_tcp_connecting(iotc_t *c)
{
    int r = iotc_transport_connect_poll(&c->net);

    if (r == IOTC_PAL_PENDING) {
        if (iotc_time_reached(c->now_ms, c->deadline_ms)) {
            iotc_conn_fail(c, IOTC_REASON_TCP, IOTC_DETAIL_TIMEOUT);
        }
        return;
    }
    if (r != 0) {
        iotc_conn_fail(c, IOTC_REASON_TCP, IOTC_DETAIL_ERROR);
        return;
    }
    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[1] = {
            IOTC_F_U32(IOTC_KEY_MS, elapsed(c)),
        };

        iotc_log(c, IOTC_LOG_INFO, IOTC_LOG_TCP_CONNECTED, f, 1);
    }
    enter(c, IOTC_TLS_HANDSHAKE, IOTC_REASON_NONE, IOTC_TLS_TIMEOUT_MS);
    c->more_work = true;   /* the first handshake message can go now */
}

static void send_connect(iotc_t *c)
{
    MQTTStatus_t status = iotc_mqtt_conn_start(c);

    if (status != MQTTSuccess) {
        iotc_conn_fail_mqtt(c, status);
        return;
    }
    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[2] = {
            IOTC_F_U32(IOTC_KEY_BYTES, (uint32_t)c->conn.connect_len),
            IOTC_F_BOOL(IOTC_KEY_CLEAN_SESSION, c->connect_info.cleanSession),
        };

        iotc_log(c, IOTC_LOG_INFO, IOTC_LOG_MQTT_CONNECT_SENT, f, 2);
    }
    enter(c, IOTC_MQTT_CONNECTING, IOTC_REASON_NONE, IOTC_CONNACK_TIMEOUT_MS);
}

static void step_tls_handshake(iotc_t *c)
{
    iotc_hs_t hs = iotc_transport_handshake_step(&c->net);

    switch (hs) {
    case IOTC_HS_DONE:
        send_connect(c);
        return;
    case IOTC_HS_FAILED: {
        iotc_reason_t why = iotc_transport_reason(&c->net);

        iotc_conn_fail(c, why == IOTC_REASON_NONE ? IOTC_REASON_TLS : why, IOTC_DETAIL_HANDSHAKE);
        return;
    }
    case IOTC_HS_AGAIN:
    case IOTC_HS_WAIT:
        /* The limit holds either way: a server that trickles data must not
         * keep the handshake going. */
        if (iotc_time_reached(c->now_ms, c->deadline_ms)) {
            iotc_conn_fail(c, IOTC_REASON_TLS, IOTC_DETAIL_TIMEOUT);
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
    c->up_ms = c->now_ms;
    c->up_long = false;
    enter(c, IOTC_CONNECTED, IOTC_REASON_NONE, 0);
    iotc_session_resume(c, session_present);
    iotc_modules_connected(c, session_present);
    memset(&e, 0, sizeof(e));
    e.type = IOTC_EV_CONNECTED;
    e.u.connected.session_present = session_present;
    e.u.connected.max_packet = iotc_mqttv_server_max_packet(&c->mqtt);
    e.u.connected.receive_max = iotc_mqttv_server_receive_max(&c->mqtt);
    iotc_emit(c, &e);
    c->more_work = true;   /* what the session has to send again */
}

static void step_mqtt_connecting(iotc_t *c)
{
    bool session_present = false;
    MQTTStatus_t status = iotc_mqtt_conn_read(&c->conn, &c->net);

    if (status == MQTTNeedMoreBytes) {
        if (iotc_time_reached(c->now_ms, c->deadline_ms)) {
            iotc_conn_fail(c, IOTC_REASON_CONNACK_TIMEOUT, IOTC_DETAIL_TIMEOUT);
        } else if (iotc_transport_rx_pending(&c->net)) {
            c->more_work = true;
        }
        return;
    }
    if (status != MQTTSuccess) {
        iotc_conn_fail_mqtt(c, status);
        return;
    }
    status = iotc_mqtt_conn_finish(c, &session_present);
    if (IOTC_LOG_ON(status == MQTTSuccess ? IOTC_LOG_INFO : IOTC_LOG_WARN)) {
        const iotc_log_field_t f[5] = {
            IOTC_F_NAME(IOTC_KEY_STATUS, (uint32_t)status),
            IOTC_F_U32(IOTC_KEY_REASON_CODE, iotc_mqtt_conn_reason_code(&c->conn)),
            IOTC_F_BOOL(IOTC_KEY_SESSION_PRESENT, session_present),
            IOTC_F_U32(IOTC_KEY_MS, elapsed(c)),
            IOTC_F_U32(IOTC_KEY_BYTES, (uint32_t)c->conn.connack_len),
        };

        iotc_log(c, status == MQTTSuccess ? IOTC_LOG_INFO : IOTC_LOG_WARN, IOTC_LOG_MQTT_CONNACK, f, 5);
    }
    if (status == MQTTServerRefused) {
        uint8_t code = iotc_mqtt_conn_reason_code(&c->conn);
        c->server.code = code;
        if (!iotc_retry_helps(code)) {
            iotc_conn_refused(c);
        }
        iotc_conn_fail(c, IOTC_REASON_CONNACK_REFUSED, IOTC_DETAIL_REFUSED);
        return;
    }
    if (status != MQTTSuccess) {
        iotc_conn_fail_mqtt(c, status);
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
            iotc_conn_fail(c, IOTC_REASON_LOST, IOTC_DETAIL_SEND);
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
    /* Forgotten in time: after 24.9 days, half the clock, it would look new. */
    if (c->refused && iotc_time_reached(c->now_ms, c->refused_at_ms + c->cfg.backoff.stable_ms)) {
        c->refused = false;
    }
    /* Counted before the clock wraps; no stable_ms is longer. */
    if (c->state == IOTC_CONNECTED && c->now_ms - c->up_ms > (uint32_t)INT32_MAX) {
        count_connected(c);
        c->up_long = true;
    }
    iotc_session_age(c);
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
    case IOTC_DISCONNECTING:
        step_disconnecting(c);
        return;
    case IOTC_IDLE:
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
    case IOTC_DISCONNECTING:
        *deadline_ms = c->deadline_ms;
        return true;
    case IOTC_CONNECTED:
        return iotc_session_deadline(c, deadline_ms);
    case IOTC_IDLE:
        break;
    }
    return false;
}
