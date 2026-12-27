/*
 * The registration module's states (REG-4 to REG-8, REG-13, REG-14;
 * api-design.md, sections 5.2 and 29): subscribe, register, and ask again
 * with backoff until the cloud answers `stored`, which opens the gate. Its
 * answer is its current word: `hold` and `refused` keep the gate shut, and
 * a later word replaces an earlier one. Only the server's refusal of a
 * subscription stops the module, for the refused delay. It runs in the
 * client's loop, on the public API and the module interface only (REG-1).
 */
#include <string.h>

#include "reg_private.h"

/* After a full command queue, or no room to send now. */
#define REG_RETRY_MS 100U
/* No deadline of its own: the loop's is an hour on, at most. */
#define REG_IDLE_MS 3600000U
/* The largest acknowledgement the module expects, besides its topic and
 * MQTT's header: the receive buffer must hold it (REG-3). A reason of 128
 * characters, and the other members, are less. */
#define REG_ACK_IN_MAX 256U

static iotc_reg_t *reg_of(iotc_module_t *m)
{
    return (iotc_reg_t *)m;   /* m is the first member */
}

/* --- Logs and events ------------------------------------------------------------ */

static void enter(iotc_reg_t *r, iotc_reg_state_t state)
{
    if (r->state == state) {
        return;
    }
    r->state = state;
    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[1] = {
            IOTC_F_NAME(IOTC_KEY_REG_STATE, (uint32_t)state),
        };

        iotc_log(r->c, IOTC_LOG_INFO, IOTC_LOG_REG_STATE, f, 1);
    }
}

/* section may be NULL. */
static void failed(iotc_reg_t *r, iotc_reg_why_t why, const char *section)
{
    if (IOTC_LOG_ON(IOTC_LOG_ERROR)) {
        iotc_log_field_t f[2] = {
            IOTC_F_NAME(IOTC_KEY_WHY, (uint32_t)why),
            IOTC_F_STR(IOTC_KEY_SECTION, section != NULL ? section : ""),
        };

        iotc_log(r->c, IOTC_LOG_ERROR, IOTC_LOG_REG_FAILED, f, section != NULL ? 2U : 1U);
    }
}

/* Said once a connection, and nothing more sent on it: the server's limit
 * holds for the whole connection, and only for it, so the next tries
 * again. The registration is never cut down to fit (CLOUD-8). */
static void server_too_small(iotc_reg_t *r, size_t len, uint32_t limit)
{
    r->limit_here = true;
    if (IOTC_LOG_ON(IOTC_LOG_ERROR)) {
        const iotc_log_field_t f[3] = {
            IOTC_F_NAME(IOTC_KEY_WHY, (uint32_t)IOTC_REG_WHY_SERVER_TOO_SMALL),
            IOTC_F_U32(IOTC_KEY_BYTES, (uint32_t)len),
            IOTC_F_U32(IOTC_KEY_LIMIT, limit),
        };

        iotc_log(r->c, IOTC_LOG_ERROR, IOTC_LOG_REG_FAILED, f, 3);
    }
}

void iotc_reg_ignored(iotc_reg_t *r, iotc_reg_why_t why)
{
    if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
        const iotc_log_field_t f[1] = {
            IOTC_F_NAME(IOTC_KEY_WHY, (uint32_t)why),
        };

        iotc_log(r->c, IOTC_LOG_WARN, IOTC_LOG_REG_IGNORED, f, 1);
    }
}

static void emit(iotc_reg_t *r, iotc_reg_event_type_t type, const char *reason)
{
    iotc_reg_event_t e;

    if (r->cfg.on_event == NULL) {
        return;
    }
    memset(&e, 0, sizeof(e));
    e.type = type;
    e.reason = reason;
    r->cfg.on_event(r->cfg.event_ctx, &e);
}

/* --- Subscribing (REG-4) ------------------------------------------------------- */

/* Subscribe what isn't held. IOTC_E_STATE: held already, or on its way,
 * after a lost session too (MQTT-6). */
static void subscribe(iotc_reg_t *r, uint32_t now)
{
    r->subscribe = iotc_module_subscribe(r->c, &r->sub_ack) == IOTC_E_FULL;
    r->subscribe_ms = now + REG_RETRY_MS;
}

/* --- Registering (REG-5) --------------------------------------------------------- */

static uint32_t random_u32(const iotc_reg_t *r, bool *ok)
{
    uint8_t b[4];

    *ok = pal_random(iotc_module_pal(r->c), b, sizeof(b)) == IOTC_OK;
    return *ok ? ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3] : 0U;
}

/* The wait for an acknowledgement: from half the limit to the limit,
 * which doubles each time to its longest. */
static uint32_t next_wait(iotc_reg_t *r)
{
    uint32_t limit = r->resend_limit;
    uint32_t longest = r->cfg.ack_timeout_ms > IOTC_REG_RESEND_MAX_MS ? r->cfg.ack_timeout_ms
                                                                      : IOTC_REG_RESEND_MAX_MS;
    uint32_t half = limit / 2U;
    bool ok;
    uint32_t jitter = random_u32(r, &ok);

    r->resend_limit = limit > longest / 2U ? longest : limit * 2U;
    return ok ? half + jitter % (limit - half + 1U) : limit;
}

/* A request ID for the connection: 8 lower-case hexadecimal digits. */
static bool new_request(iotc_reg_t *r)
{
    static const char hex[] = "0123456789abcdef";
    bool ok;
    uint32_t id = random_u32(r, &ok);

    if (!ok) {
        return false;
    }
    for (size_t i = 0; i < 8U; i++) {
        r->req[i] = hex[(id >> (28U - 4U * i)) & 0x0FU];
    }
    r->req[8] = '\0';
    r->req_known = true;
    return true;
}

static void send_registration(iotc_reg_t *r, uint32_t now)
{
    iotc_msg_t msg;
    const char *section = NULL;
    size_t len = 0;
    uint32_t limit = 0;
    iotc_status_t status;

    if (!r->req_known && !new_request(r)) {
        failed(r, IOTC_REG_WHY_RANDOM, NULL);
        r->send_ms = now + next_wait(r);
        return;
    }
    status = iotc_reg_write(r, &len, &section);
    if (status != IOTC_OK) {
        failed(r, status == IOTC_E_TOO_LARGE ? IOTC_REG_WHY_TOO_LARGE : IOTC_REG_WHY_SECTION, section);
        r->send_ms = now + next_wait(r);
        return;
    }
    memset(&msg, 0, sizeof(msg));
    msg.topic = r->topic_register;
    msg.topic_len = (uint16_t)strlen(r->topic_register);
    msg.payload = (const uint8_t *)r->payload;
    msg.payload_len = len;
    status = iotc_module_publish(r->c, &r->m, &msg, NULL);
    if (status == IOTC_E_FULL) {
        r->send_ms = now + REG_RETRY_MS;   /* no room now */
        return;
    }
    if (status != IOTC_OK && iotc_module_over_server(r->c, &msg, &limit)) {
        server_too_small(r, len, limit);
        return;
    }
    if (status != IOTC_OK) {
        failed(r, IOTC_REG_WHY_TOO_LARGE, NULL);   /* grown past the profile's limit since the start */
        r->send_ms = now + next_wait(r);
        return;
    }
    if (r->attempt == 0U) {
        r->first_ms = now;
    }
    r->attempt++;
    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[3] = {
            IOTC_F_STR(IOTC_KEY_REQ, r->req),
            IOTC_F_U32(IOTC_KEY_ATTEMPT, r->attempt),
            IOTC_F_U32(IOTC_KEY_BYTES, (uint32_t)len),
        };

        iotc_log(r->c, IOTC_LOG_INFO, IOTC_LOG_REG_SENT, f, 3);
    }
    r->send_ms = now + next_wait(r);
}

/* --- Refused and held (REG-6, REG-13) --------------------------------------------------- */

/* Whether the module asks again: until `stored`, unless the server
 * refused a subscription, on this connection or within the refused delay
 * on a later one (REG-14). */
static bool asking(const iotc_reg_t *r)
{
    return r->state == IOTC_REG_REGISTERING || r->state == IOTC_REG_HELD ||
           (r->state == IOTC_REG_REFUSED && !r->refused_here && !r->refused_wait);
}

static const char *keep_reason(iotc_reg_t *r, const char *reason, size_t len)
{
    if (reason == NULL) {
        r->reason[0] = '\0';
        return NULL;
    }
    if (len > IOTC_REG_REASON_MAX) {
        len = IOTC_REG_REASON_MAX;
    }
    memcpy(r->reason, reason, len);
    r->reason[len] = '\0';
    return r->reason;
}

/* The server won't let the device read its answers: nothing more on this
 * connection, and no registration on a later one until the refused delay
 * is over. */
static void refuse(iotc_reg_t *r, const char *reason, size_t len)
{
    iotc_mqtt_settings_t s;

    iotc_module_mqtt_settings(r->c, &s);
    r->refused_here = true;
    r->refused_wait = true;
    r->refused_until = iotc_module_now(r->c) + s.backoff.refused_ms;
    iotc_module_hold(r->c, &r->m, false);
    enter(r, IOTC_REG_REFUSED);
    emit(r, IOTC_REG_EV_REFUSED, keep_reason(r, reason, len));
}

/* --- What arrives ------------------------------------------------------------------- */

static bool str_is(const char *s, size_t len, const char *expected)
{
    return len == strlen(expected) && memcmp(s, expected, len) == 0;
}

/* c2d/{serial}/register/ack (REG-6, REG-7). */
static void on_ack(void *ctx, const iotc_rx_msg_t *m)
{
    iotc_reg_t *r = ctx;
    iotc_json_t j;
    uint32_t v = 0;
    const char *req = NULL;
    const char *result = NULL;
    const char *reason = NULL;
    size_t req_len = 0;
    size_t result_len = 0;
    size_t reason_len = 0;
    iotc_reg_state_t word;
    uint32_t result_id;
    bool has_reason;

    if (iotc_json_parse(&j, (const char *)m->payload, m->payload_len) != IOTC_OK ||
        iotc_json_get_u32(&j, "v", &v) != IOTC_OK || v != 1U ||
        iotc_json_get_str(&j, "req", &req, &req_len) != IOTC_OK ||
        iotc_json_get_str(&j, "result", &result, &result_len) != IOTC_OK) {
        iotc_reg_ignored(r, IOTC_REG_WHY_INVALID);
        return;
    }
    has_reason = iotc_json_get_str(&j, "reason", &reason, &reason_len) == IOTC_OK;
    if (str_is(result, result_len, "stored")) {
        word = IOTC_REG_REGISTERED;
        result_id = 0U;
    } else if (str_is(result, result_len, "refused") && has_reason) {
        word = IOTC_REG_REFUSED;
        result_id = 1U;
    } else if (str_is(result, result_len, "hold")) {
        word = IOTC_REG_HELD;
        result_id = 2U;
    } else {
        iotc_reg_ignored(r, IOTC_REG_WHY_INVALID);
        return;
    }
    if (!r->req_known || r->attempt == 0U || !str_is(req, req_len, r->req)) {
        iotc_reg_ignored(r, IOTC_REG_WHY_OTHER_REQUEST);
        return;
    }
    /* The cloud's current word (REG-7): the same again changes nothing. */
    if ((!asking(r) && r->state != IOTC_REG_REGISTERED) || r->state == word) {
        iotc_reg_ignored(r, IOTC_REG_WHY_REPEATED);
        return;
    }
    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[3] = {
            IOTC_F_NAME(IOTC_KEY_RESULT, result_id),
            IOTC_F_U32(IOTC_KEY_ATTEMPT, r->attempt),
            IOTC_F_U32(IOTC_KEY_MS, iotc_module_now(r->c) - r->first_ms),
        };

        iotc_log(r->c, result_id == 0U ? IOTC_LOG_INFO : IOTC_LOG_WARN, IOTC_LOG_REG_ACK, f, 3);
    }
    if (word != IOTC_REG_REFUSED && r->cfg.model.answered != NULL) {
        r->cfg.model.answered(r->cfg.model.ctx);   /* before the gate: the model is ready for what follows */
    }
    if (word == IOTC_REG_REGISTERED) {
        enter(r, IOTC_REG_REGISTERED);
        iotc_module_gate(r->c, &r->m, true);
        emit(r, IOTC_REG_EV_REGISTERED, NULL);
        return;
    }
    if (r->state == IOTC_REG_REGISTERED) {
        /* Stopped while registered: shut the gate, and ask again from
         * where the backoff was. */
        iotc_module_gate(r->c, &r->m, false);
        r->send_ms = iotc_module_now(r->c) + next_wait(r);
    }
    iotc_module_hold(r->c, &r->m, word == IOTC_REG_HELD);   /* maintenance passes while held (REG-15) */
    enter(r, word);
    emit(r, word == IOTC_REG_HELD ? IOTC_REG_EV_HELD : IOTC_REG_EV_REFUSED,
         keep_reason(r, has_reason ? reason : NULL, reason_len));
}

/* --- The hooks ------------------------------------------------------------------------ */

static void on_connected(iotc_module_t *m, bool session_present)
{
    iotc_reg_t *r = reg_of(m);

    (void)session_present;   /* subscriptions the session kept are simply held */
    r->req_known = false;
    r->attempt = 0;
    r->refused_here = false;
    r->limit_here = false;   /* a new server, or the same with new limits */
    r->resend_limit = r->cfg.ack_timeout_ms;
    enter(r, r->refused_wait ? IOTC_REG_REFUSED : IOTC_REG_SUBSCRIBING);
    subscribe(r, iotc_module_now(r->c));
}

static void on_disconnected(iotc_module_t *m)
{
    iotc_reg_t *r = reg_of(m);
    bool was_registered = r->state == IOTC_REG_REGISTERED;

    iotc_module_gate(r->c, m, false);   /* every connection starts unregistered (REG-8) */
    iotc_module_hold(r->c, m, false);
    r->subscribe = false;
    r->req_known = false;
    enter(r, IOTC_REG_OFFLINE);
    if (was_registered) {
        emit(r, IOTC_REG_EV_UNREGISTERED, NULL);
    }
}

static void on_event(iotc_module_t *m, const iotc_event_t *e)
{
    iotc_reg_t *r = reg_of(m);
    const iotc_sub_t *s;

    if (e->type != IOTC_EV_SUBSCRIBED || e->u.subscription.ok) {
        return;
    }
    s = e->u.subscription.sub;
    if (s != &r->sub_ack || r->state == IOTC_REG_OFFLINE) {
        return;
    }
    if (e->u.subscription.server.code >= 0x80U) {
        /* The server won't let the device read its answers. */
        static const char why[] = "subscription refused";

        failed(r, IOTC_REG_WHY_SUBSCRIBE_REFUSED, NULL);
        refuse(r, why, sizeof(why) - 1U);
    } else if (e->u.subscription.why == IOTC_FAIL_TOO_LARGE || e->u.subscription.why == IOTC_FAIL_NOT_ALLOWED) {
        /* The server's limits: it can't pass on this connection. Said
         * once, and not asked again on it; the next tries (MQTT-11). */
        failed(r, e->u.subscription.why == IOTC_FAIL_TOO_LARGE ? IOTC_REG_WHY_SERVER_TOO_SMALL : IOTC_REG_WHY_NOT_ALLOWED,
               "topic");
        r->limit_here = true;
    } else {
        /* Not sent: again after a while, not at the next step. What kept it
         * from going, a server's Maximum Packet Size below it say, may not
         * pass, and asking at once would wake the client in a loop. */
        r->subscribe = true;
        r->subscribe_ms = iotc_module_now(r->c) + REG_RETRY_MS;
    }
}

static uint32_t on_step(iotc_module_t *m, uint32_t now)
{
    iotc_reg_t *r = reg_of(m);
    uint32_t deadline = now + REG_IDLE_MS;

    if (r->refused_wait) {
        if ((int32_t)(now - r->refused_until) >= 0) {
            r->refused_wait = false;
            if (r->state == IOTC_REG_REFUSED && !r->refused_here) {
                enter(r, IOTC_REG_SUBSCRIBING);
            }
        } else if ((int32_t)(r->refused_until - deadline) < 0) {
            deadline = r->refused_until;
        }
    }
    if (r->state == IOTC_REG_OFFLINE) {
        return deadline;
    }
    if (r->subscribe && !r->limit_here) {
        if ((int32_t)(now - r->subscribe_ms) >= 0) {
            subscribe(r, now);
        }
        if (r->subscribe && (int32_t)(r->subscribe_ms - deadline) < 0) {
            deadline = r->subscribe_ms;
        }
    }
    if (r->state == IOTC_REG_SUBSCRIBING && iotc_module_subscribed(r->c, &r->sub_ack)) {
        iotc_reg_model_state_t model =
            r->cfg.model.ready != NULL ? r->cfg.model.ready(r->cfg.model.ctx) : IOTC_REG_MODEL_READY;

        if (model == IOTC_REG_MODEL_READY) {
            enter(r, IOTC_REG_REGISTERING);
            r->send_ms = now;
        } else if (model == IOTC_REG_MODEL_REFUSED) {
            /* The server won't let the model read what the cloud sends. */
            static const char why[] = "subscription refused";

            failed(r, IOTC_REG_WHY_SUBSCRIBE_REFUSED, NULL);
            refuse(r, why, sizeof(why) - 1U);
        } else if ((int32_t)(now + REG_RETRY_MS - deadline) < 0) {
            deadline = now + REG_RETRY_MS;   /* the model's subscription: look again */
        }
    }
    if (asking(r) && !r->limit_here) {
        if ((int32_t)(now - r->send_ms) >= 0) {
            send_registration(r, now);
        }
        if ((int32_t)(r->send_ms - deadline) < 0) {
            deadline = r->send_ms;
        }
    }
    return deadline;
}

/* --- Starting (REG-3) ------------------------------------------------------------------- */

/* "c2d/" or "d2c/", the serial, and the rest, into buf of cap bytes;
 * false if it doesn't fit. */
static bool topic(char *buf, size_t cap, const char *dir, const char *serial, const char *rest)
{
    const char *parts[3] = { dir, serial, rest };
    size_t len = 0;

    for (size_t p = 0; p < 3U; p++) {
        for (const char *ch = parts[p]; *ch != '\0'; ch++) {
            if (len + 1U >= cap) {
                return false;
            }
            buf[len++] = *ch;
        }
    }
    buf[len] = '\0';
    return true;
}

static bool topics_ok(iotc_reg_t *r)
{
    const char *serial = iotc_serial(r->c);

    if (!topic(r->topic_register, sizeof(r->topic_register), "d2c/", serial, "/register") ||
        !topic(r->topic_ack, sizeof(r->topic_ack), "c2d/", serial, "/register/ack")) {
        return false;
    }
    return iotc_module_topic_ok(r->c, r->topic_register, strlen(r->topic_register), false) &&
           iotc_module_topic_ok(r->c, r->topic_ack, strlen(r->topic_ack), true);
}

/* The application's sections: names as the contract has them, none
 * twice, none the client's, and their functions. */
static const char *config_error(const iotc_reg_config_t *cfg)
{
    if ((cfg->n_sections != 0U && cfg->sections == NULL) ||
        cfg->n_sections > IOTC_REG_MEMBERS_MAX - IOTC_REG_OWN_MEMBERS || cfg->ack_timeout_ms > INT32_MAX) {
        return "";
    }
    for (size_t i = 0; i < cfg->n_sections; i++) {
        const iotc_reg_section_t *s = &cfg->sections[i];
        if (!iotc_module_name_ok(s->name) || iotc_reg_reserved(s->name) || s->write == NULL) {
            return s->name != NULL ? s->name : "";
        }
        for (size_t k = 0; k < i; k++) {
            if (strcmp(cfg->sections[k].name, s->name) == 0) {
                return s->name;
            }
        }
    }
    return NULL;
}

iotc_status_t iotc_reg_init(iotc_reg_t *r, iotc_t *c, const iotc_reg_config_t *cfg)
{
    const char *bad;
    const char *section = NULL;
    iotc_conn_info_t info;
    iotc_msg_t msg;
    size_t len = 0;
    iotc_status_t status;

    if (r == NULL || c == NULL || cfg == NULL) {
        return IOTC_E_ARG;
    }
    if (iotc_serial(c)[0] == '\0') {
        return IOTC_E_STATE;   /* before iotc_init() */
    }
    memset(r, 0, sizeof(*r));
    r->c = c;
    bad = config_error(cfg);
    if (bad != NULL) {
        failed(r, IOTC_REG_WHY_CONFIG, bad);
        return IOTC_E_ARG;
    }
    r->cfg = *cfg;
    if (r->cfg.ack_timeout_ms == 0U) {
        r->cfg.ack_timeout_ms = IOTC_REG_ACK_TIMEOUT_MS;
    }

    /* The topics, within the profile's limits (MQTT-10), and an
     * acknowledgement within the receive buffer. */
    iotc_module_conn_info(c, &info);
    if (!topics_ok(r) || strlen(r->topic_ack) + REG_ACK_IN_MAX + 16U > info.max_packet) {
        failed(r, IOTC_REG_WHY_TOO_LARGE, "topic");
        return IOTC_E_TOO_LARGE;
    }

    /* The registration as it is now, with a request ID's length. */
    memset(r->req, '0', 8U);
    r->req[8] = '\0';
    status = iotc_reg_write(r, &len, &section);
    if (status != IOTC_OK) {
        failed(r, status == IOTC_E_TOO_LARGE ? IOTC_REG_WHY_TOO_LARGE : IOTC_REG_WHY_SECTION, section);
        return status;
    }
    memset(&msg, 0, sizeof(msg));
    msg.topic = r->topic_register;
    msg.topic_len = (uint16_t)strlen(r->topic_register);
    msg.payload = (const uint8_t *)r->payload;
    msg.payload_len = len;
    if (iotc_module_check_publish(c, &msg) != IOTC_OK) {
        failed(r, IOTC_REG_WHY_TOO_LARGE, NULL);   /* over the profile's limit or the send buffer */
        return IOTC_E_TOO_LARGE;
    }
    r->req[0] = '\0';

    r->sub_ack.filter = r->topic_ack;
    r->sub_ack.on_message = on_ack;
    r->sub_ack.ctx = r;

    r->m.name = "reg";
    r->m.on_connected = on_connected;
    r->m.on_disconnected = on_disconnected;
    r->m.on_event = on_event;
    r->m.on_step = on_step;
    status = iotc_attach(c, &r->m);
    if (status != IOTC_OK) {
        return status;
    }
    iotc_module_gate(c, &r->m, false);   /* until the cloud has stored the registration (REG-8) */
    r->state = IOTC_REG_OFFLINE;
    return IOTC_OK;
}

iotc_reg_state_t iotc_reg_state(const iotc_reg_t *r)
{
    return r->state;
}
