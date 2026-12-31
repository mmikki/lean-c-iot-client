/*
 * The module interface (CLOUD-4, REG-8; api-design.md, section 4.5): hooks
 * into the loop, the gate on the application's publishes, and modules' own
 * publishes. Everything here runs in the client's loop.
 */
#include <string.h>

#include "core.h"
#include "iotc/iotc_module.h"
#include "iotc/iotc_profile.h"
#include "iotc_time.h"
#include "mqtt_api.h"
#include "transport.h"

iotc_status_t iotc_attach(iotc_t *c, iotc_module_t *m)
{
    iotc_module_t **at;

    if (c == NULL || m == NULL) {
        return IOTC_E_ARG;
    }
    if (c->stats.steps != 0U) {
        return IOTC_E_STATE;   /* before the first step */
    }
    for (at = &c->modules; *at != NULL; at = &(*at)->next_) {
        if (*at == m) {
            return IOTC_E_STATE;
        }
    }
    m->next_ = NULL;
    m->gate_closed_ = false;
    m->held_ = false;
    *at = m;
    return IOTC_OK;
}

void iotc_module_gate(iotc_t *c, iotc_module_t *m, bool open)
{
    if (m->gate_closed_ != open) {
        return;   /* as it is already */
    }
    m->gate_closed_ = !open;
    if (open) {
        m->held_ = false;
        c->more_work = true;   /* the application's kept publishes go now */
    }
    pal_lock(c->pal);
    if (open) {
        c->gated--;
    } else {
        c->gated++;
    }
    pal_unlock(c->pal);
}

void iotc_module_hold(iotc_t *c, iotc_module_t *m, bool held)
{
    (void)c;
    m->held_ = held && m->gate_closed_;
}

/* Every module that shut the gate holds it: true too if none did. */
static bool open_or_held(const iotc_t *c)
{
    for (const iotc_module_t *m = c->modules; m != NULL; m = m->next_) {
        if (m->gate_closed_ && !m->held_) {
            return false;
        }
    }
    return true;
}

/* Whether a message on a subscription passes the gate (REG-15): it is
 * open, the subscription is a module's, or it is marked while_held and
 * every module that shut the gate holds it. */
bool iotc_modules_let_in(const iotc_t *c, const iotc_sub_t *s)
{
    if (c->gated == 0U || s->module_) {
        return true;
    }
    return s->while_held && open_or_held(c);
}

bool iotc_module_may_tell(const iotc_t *c)
{
    return c->state == IOTC_CONNECTED && open_or_held(c);
}

bool iotc_module_name_ok(const char *name)
{
    size_t len;

    if (name == NULL || !(name[0] >= 'a' && name[0] <= 'z')) {
        return false;
    }
    len = strlen(name);
    if (len > 32U) {
        return false;
    }
    for (size_t i = 1; i < len; i++) {
        char ch = name[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')) {
            return false;
        }
    }
    return true;
}

bool iotc_module_gate_open(const iotc_t *c)
{
    bool open;

    pal_lock(c->pal);
    open = c->gated == 0;
    pal_unlock(c->pal);
    return open;
}

iotc_status_t iotc_module_publish(iotc_t *c, const iotc_module_t *m, const iotc_msg_t *msg, uint32_t *id)
{
    iotc_cmd_t cmd;
    iotc_status_t status;
    bool taken;

    if (c == NULL || m == NULL) {
        return IOTC_E_ARG;
    }
    status = iotc_publish_check(c, msg);
    if (status != IOTC_OK) {
        return status;
    }
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = IOTC_CMD_PUBLISH;
    cmd.u.msg = *msg;
    cmd.taken_ms = c->now_ms;
    pal_lock(c->pal);
    taken = iotc_publish_take(c, msg->qos, true, &cmd.id);
    pal_unlock(c->pal);
    if (!taken) {
        return IOTC_E_FULL;
    }
    /* Not queued: it goes now, or the module tries again later. */
    if (!iotc_session_publish(c, &cmd, true)) {
        iotc_publish_untake(c, msg->qos);
        return IOTC_E_FULL;
    }
    if (id != NULL) {
        *id = cmd.id;
    }
    return IOTC_OK;
}

/* --- The hooks ---------------------------------------------------------------- */

void iotc_modules_connected(iotc_t *c, bool session_present)
{
    for (iotc_module_t *m = c->modules; m != NULL; m = m->next_) {
        if (m->on_connected != NULL) {
            m->on_connected(m, session_present);
        }
    }
}

void iotc_modules_disconnected(iotc_t *c)
{
    for (iotc_module_t *m = c->modules; m != NULL; m = m->next_) {
        if (m->on_disconnected != NULL) {
            m->on_disconnected(m);
        }
    }
}

void iotc_modules_event(iotc_t *c, const iotc_event_t *e)
{
    for (iotc_module_t *m = c->modules; m != NULL; m = m->next_) {
        if (m->on_event != NULL) {
            m->on_event(m, e);
        }
    }
}

bool iotc_modules_step(iotc_t *c, uint32_t *deadline)
{
    bool any = false;

    for (iotc_module_t *m = c->modules; m != NULL; m = m->next_) {
        if (m->on_step != NULL) {
            uint32_t d = m->on_step(m, c->now_ms);
            *deadline = any ? iotc_time_earlier(*deadline, d) : d;
            any = true;
        }
    }
    return any;
}

/* --- A module's own work ------------------------------------------------------------ */

iotc_pal_t *iotc_module_pal(const iotc_t *c)
{
    return c->pal;
}

/* Writable: the buffer is the client's, lent. */
// cppcheck-suppress constParameterPointer
uint8_t *iotc_module_scratch(iotc_t *c, size_t *len)
{
    if (c->stats.steps != 0U) {
        *len = 0;
        return NULL;
    }
    *len = sizeof(c->buffer);
    return c->buffer;
}

uint32_t iotc_module_now(const iotc_t *c)
{
    return c->now_ms;
}

void iotc_module_set_config_waits(iotc_t *c, bool waits)
{
    c->config_waits = waits;
}

bool iotc_module_config_waits(const iotc_t *c)
{
    return c->config_waits;
}

bool iotc_module_topic_ok(const iotc_t *c, const char *topic, size_t len, bool filter)
{
    return filter ? iotc_topic_filter_ok(c->cfg.profile, topic, len) : iotc_topic_name_ok(c->cfg.profile, topic, len);
}

bool iotc_module_props_ok(const iotc_props_t *p)
{
    return iotc_props_ok(p);
}

uint16_t iotc_module_publish_rate(const iotc_t *c)
{
    return c != NULL && c->cfg.profile != NULL ? c->cfg.profile->publish_per_s : 0U;
}

iotc_status_t iotc_module_check_publish(const iotc_t *c, const iotc_msg_t *m)
{
    iotc_status_t status = iotc_publish_check(c, m);

    return status == IOTC_E_STATE ? IOTC_OK : status;   /* any state */
}

bool iotc_module_over_server(const iotc_t *c, const iotc_msg_t *m, uint32_t *limit)
{
    if (m == NULL || !iotc_publish_over_server(c, m)) {
        return false;
    }
    if (limit != NULL) {
        *limit = iotc_mqttv_server_max_packet(&c->mqtt);
    }
    return true;
}

/* --- For the client's own sections and domains (CFG-8, REG-10) --------------------- */

iotc_status_t iotc_module_log_level(iotc_t *c, uint8_t log_module, int level)
{
    if (c == NULL || log_module >= IOTC_LOG_MODULE_SLOTS || level < IOTC_LOG_LEVEL_OFF || level > (int)IOTC_LOG_DEBUG) {
        return IOTC_E_ARG;
    }
    if (level > IOTC_LOG_LEVEL) {
        level = IOTC_LOG_LEVEL;   /* what the build kept (LOG-3) */
    }
    for (uint8_t i = 0; i < IOTC_LOG_MODULE_SLOTS; i++) {
        if (log_module == 0U || i == log_module) {
            c->log_level[i] = (int8_t)level;
        }
    }
    return IOTC_OK;
}

int iotc_module_get_log_level(const iotc_t *c, uint8_t log_module)
{
    return log_module < IOTC_LOG_MODULE_SLOTS ? c->log_level[log_module] : IOTC_LOG_LEVEL_OFF;
}

void iotc_module_mqtt_settings(const iotc_t *c, iotc_mqtt_settings_t *out)
{
    out->keep_alive_s = c->next_set ? c->next_keep_alive_s : c->cfg.keep_alive_s;
    out->backoff = c->next_set ? c->next_backoff : c->cfg.backoff;
}

iotc_status_t iotc_module_check_mqtt(const iotc_t *c, const iotc_mqtt_settings_t *s)
{
    const iotc_profile_t *p;
    const iotc_backoff_t *b;

    if (c == NULL || s == NULL) {
        return IOTC_E_ARG;
    }
    p = c->cfg.profile;
    b = &s->backoff;
    /* As iotc_init() checks them, after its defaults: none is 0 here, and
     * deadlines stay within 2^31 ms of now (iotc_time.h). */
    if (s->keep_alive_s > p->keep_alive_max || s->keep_alive_s < p->keep_alive_min ||
        (s->keep_alive_s == 0U && p->keep_alive_min != 0U)) {
        return IOTC_E_ARG;
    }
    if (b->base_ms == 0U || b->base_ms > b->max_ms || b->max_ms > INT32_MAX || b->stable_ms == 0U ||
        b->stable_ms > INT32_MAX || b->refused_ms == 0U || b->refused_max_ms < b->refused_ms ||
        b->refused_max_ms > IOTC_REFUSED_CAP_MS) {
        return IOTC_E_ARG;
    }
    return IOTC_OK;
}

iotc_status_t iotc_module_set_mqtt(iotc_t *c, const iotc_mqtt_settings_t *s)
{
    iotc_status_t status = iotc_module_check_mqtt(c, s);

    if (status != IOTC_OK) {
        return status;
    }
    c->next_keep_alive_s = s->keep_alive_s;
    c->next_backoff = s->backoff;
    c->next_set = true;
    return IOTC_OK;
}

void iotc_module_conn_info(const iotc_t *c, iotc_conn_info_t *out)
{
    out->mqtt_version = IOTC_MQTT_V311 ? 4U : 5U;
    out->tls_version = iotc_transport_tls_version(&c->net);
    out->max_packet = IOTC_MQTT_BUFFER;
    out->server_receive_max = c->state == IOTC_CONNECTED ? iotc_mqttv_server_receive_max(&c->mqtt) : 0U;
    out->server_max_qos = c->state == IOTC_CONNECTED ? iotc_mqttv_server_max_qos(&c->mqtt) : 1U;
    out->server_retain = c->state != IOTC_CONNECTED || iotc_mqttv_server_retain(&c->mqtt);
    out->server_wildcards = c->state != IOTC_CONNECTED || iotc_mqttv_server_wildcards(&c->mqtt);
}
