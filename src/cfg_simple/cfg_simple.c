/*
 * The simple configuration model as a module (iotc_cfg_simple.h): it
 * subscribes to c2d/{serial}/config/+ on each connection, takes the
 * domains that arrive once the registration is stored (config.c), sends
 * their acknowledgements from its step, and gives registration its config
 * section, each domain's version (CFG-4). Registration waits for its
 * subscription, so that nothing the cloud sends once it has stored the
 * registration is lost; a subscription the server refuses is the
 * registration's refusal (REG-6).
 */
#include <stdio.h>
#include <string.h>

#include "cfg_simple_private.h"

/* After a full command queue. */
#define CFG_RETRY_MS 100U
/* No deadline of its own: the loop's is an hour on, at most. */
#define CFG_IDLE_MS 3600000U

static iotc_cfg_simple_t *simple_of(iotc_module_t *m)
{
    return (iotc_cfg_simple_t *)m;   /* m is the first member */
}

/* --- Logs ------------------------------------------------------------------------------ */

/* section may be NULL: as reg.failed, the registration module's event. */
static void failed(const iotc_cfg_simple_t *r, iotc_reg_why_t why, const char *section)
{
    if (IOTC_LOG_ON(IOTC_LOG_ERROR)) {
        iotc_log_field_t f[2] = {
            IOTC_F_NAME(IOTC_KEY_WHY, (uint32_t)why),
            IOTC_F_STR(IOTC_KEY_SECTION, section != NULL ? section : ""),
        };

        iotc_log(r->c, IOTC_LOG_ERROR, IOTC_LOG_REG_FAILED, f, section != NULL ? 2U : 1U);
    }
}

void cfg_simple_ignored(iotc_cfg_simple_t *r, iotc_reg_why_t why)
{
    if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
        const iotc_log_field_t f[1] = {
            IOTC_F_NAME(IOTC_KEY_WHY, (uint32_t)why),
        };

        iotc_log(r->c, IOTC_LOG_WARN, IOTC_LOG_REG_IGNORED, f, 1);
    }
}

bool cfg_simple_name_ok(const char *name)
{
    size_t len;

    if (name == NULL || !(name[0] >= 'a' && name[0] <= 'z')) {
        return false;
    }
    len = strlen(name);
    if (len > IOTC_CFG_SIMPLE_NAME_MAX) {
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

/* --- Subscribing --------------------------------------------------------------------- */

/* IOTC_E_STATE: held already, or on its way, after a lost session too. */
static void subscribe(iotc_cfg_simple_t *r, uint32_t now)
{
    r->subscribe = iotc_module_subscribe(r->c, &r->sub) == IOTC_E_FULL;
    r->subscribe_ms = now + CFG_RETRY_MS;
}

/* c2d/{serial}/config/{domain} (config.c). */
static void on_config(void *ctx, const iotc_rx_msg_t *m)
{
    cfg_simple_on_config(ctx, m);
}

/* --- The hooks ------------------------------------------------------------------------- */

static void on_connected(iotc_module_t *m, bool session_present)
{
    iotc_cfg_simple_t *r = simple_of(m);
    iotc_conn_info_t info;

    (void)session_present;   /* a subscription the session kept is simply held */
    r->connected = true;
    r->sub_refused = false;
    iotc_module_conn_info(r->c, &info);
    if (!info.server_wildcards) {
        /* config/+ can't be had: a refusal for this connection, said once,
         * which registration takes as the server's own (REG-6). */
        failed(r, IOTC_REG_WHY_NO_WILDCARDS, NULL);
        r->sub_refused = true;
        return;
    }
    subscribe(r, iotc_module_now(r->c));
}

static void on_disconnected(iotc_module_t *m)
{
    iotc_cfg_simple_t *r = simple_of(m);

    r->connected = false;
    r->answered = false;
    r->subscribe = false;
    r->n_acks = 0;   /* for a connection that is gone: the cloud sends the domains again */
}

static void on_event(iotc_module_t *m, const iotc_event_t *e)
{
    iotc_cfg_simple_t *r = simple_of(m);

    if (e->type != IOTC_EV_SUBSCRIBED || e->u.subscription.ok || e->u.subscription.sub != &r->sub ||
        !r->connected) {
        return;
    }
    if (e->u.subscription.server.code >= 0x80U) {
        r->sub_refused = true;   /* the server won't let the device read its domains */
    } else if (e->u.subscription.why == IOTC_FAIL_TOO_LARGE || e->u.subscription.why == IOTC_FAIL_NOT_ALLOWED) {
        /* The server's limits: it can't pass on this connection. Said
         * once, and not asked again on it; the next tries (MQTT-11). */
        failed(r, e->u.subscription.why == IOTC_FAIL_TOO_LARGE ? IOTC_REG_WHY_SERVER_TOO_SMALL : IOTC_REG_WHY_NOT_ALLOWED,
               "topic");
    } else {
        /* Not sent: again after a while, not at the next step. What kept it
         * from going, a server's Maximum Packet Size below it say, may not
         * pass, and asking at once would wake the client in a loop. */
        r->subscribe = true;
        r->subscribe_ms = iotc_module_now(r->c) + CFG_RETRY_MS;
    }
}

static uint32_t on_step(iotc_module_t *m, uint32_t now)
{
    iotc_cfg_simple_t *r = simple_of(m);
    uint32_t deadline = now + CFG_IDLE_MS;

    if (!r->connected) {
        return deadline;
    }
    if (r->subscribe) {
        if ((int32_t)(now - r->subscribe_ms) >= 0) {
            subscribe(r, now);
        }
        if (r->subscribe && (int32_t)(r->subscribe_ms - deadline) < 0) {
            deadline = r->subscribe_ms;
        }
    }
    if (r->n_acks != 0U && cfg_simple_open(r)) {
        if ((int32_t)(now - r->ack_ms) >= 0) {
            cfg_simple_send_acks(r, now);
        }
        if (r->n_acks != 0U && (int32_t)(r->ack_ms - deadline) < 0) {
            deadline = r->ack_ms;
        }
    }
    return deadline;
}

/* --- Registration's model hook ---------------------------------------------------------- */

/* Each domain's version (CFG-4): the client's, then the application's. */
static iotc_status_t write_config(iotc_json_writer_t *w, void *ctx)
{
    iotc_cfg_simple_t *r = ctx;

    for (size_t i = 0; i < CFG_SIMPLE_OWN_DOMAINS + r->cfg.n_domains; i++) {
        void *dctx;
        iotc_json_str(w, cfg_simple_domain(r, i, &dctx)->name, r->version[i]);
    }
    return IOTC_OK;
}

static iotc_reg_model_state_t ready(void *ctx)
{
    const iotc_cfg_simple_t *r = ctx;

    if (r->sub_refused) {
        return IOTC_REG_MODEL_REFUSED;
    }
    return iotc_module_subscribed(r->c, &r->sub) ? IOTC_REG_MODEL_READY : IOTC_REG_MODEL_WAIT;
}

bool cfg_simple_open(const iotc_cfg_simple_t *r)
{
    return r->answered || iotc_module_gate_open(r->c);
}

static void answered(void *ctx)
{
    iotc_cfg_simple_t *r = ctx;

    r->answered = r->connected;
}

iotc_reg_model_t iotc_cfg_simple_model(iotc_cfg_simple_t *s)
{
    iotc_reg_model_t model = { write_config, ready, s, answered };

    return model;
}

/* --- Starting ----------------------------------------------------------------------------- */

/* The application's domains: names as the contract has them, none twice,
 * none the client's, and their functions. NULL, or the name at fault. */
static const char *config_error(const iotc_cfg_simple_config_t *cfg)
{
    if ((cfg->n_domains != 0U && cfg->domains == NULL) || cfg->n_domains > IOTC_CFG_SIMPLE_DOMAINS_MAX) {
        return "";
    }
    for (size_t i = 0; i < cfg->n_domains; i++) {
        const iotc_cfg_domain_t *d = &cfg->domains[i];
        if (!cfg_simple_name_ok(d->name) || d->check == NULL || d->apply == NULL) {
            return d->name != NULL ? d->name : "";
        }
        for (size_t k = 0; k < CFG_SIMPLE_OWN_DOMAINS + i; k++) {
            const char *other = k < CFG_SIMPLE_OWN_DOMAINS ? cfg_simple_own_domains[k].name
                                                           : cfg->domains[k - CFG_SIMPLE_OWN_DOMAINS].name;
            if (strcmp(other, d->name) == 0) {
                return d->name;
            }
        }
    }
    return NULL;
}

/* c2d/{serial}/config/+, and an acknowledgement's topic with the longest
 * domain name, within the profile's limits (MQTT-10). */
static bool topics_ok(iotc_cfg_simple_t *r)
{
    static const char longest[] = "/config/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/ack";
    char ack[IOTC_SERIAL_MAX + sizeof(longest) + 4U];
    const char *serial = iotc_serial(r->c);
    int n = snprintf(r->topic, sizeof(r->topic), "c2d/%s/config/+", serial);
    int k = snprintf(ack, sizeof(ack), "d2c/%s%s", serial, longest);

    return n > 0 && (size_t)n < sizeof(r->topic) && k > 0 && (size_t)k < sizeof(ack) &&
           iotc_module_topic_ok(r->c, r->topic, (size_t)n, true) && iotc_module_topic_ok(r->c, ack, (size_t)k, false);
}

iotc_status_t iotc_cfg_simple_init(iotc_cfg_simple_t *s, iotc_t *c, const iotc_cfg_simple_config_t *cfg)
{
    const char *bad;
    iotc_status_t status;

    if (s == NULL || c == NULL || cfg == NULL) {
        return IOTC_E_ARG;
    }
    if (iotc_serial(c)[0] == '\0') {
        return IOTC_E_STATE;   /* before iotc_init() */
    }
    memset(s, 0, sizeof(*s));
    s->c = c;
    bad = config_error(cfg);
    if (bad != NULL) {
        failed(s, IOTC_REG_WHY_CONFIG, bad);
        return IOTC_E_ARG;
    }
    s->cfg = *cfg;
    for (size_t i = 0; i < IOTC_CFG_SIMPLE_DOMAINS_ALL; i++) {
        s->version[i][0] = '0';   /* none yet: the built-in defaults (CFG-5) */
    }
    iotc_module_mqtt_settings(c, &s->builtin);   /* the mqtt domain's defaults */
    if (!topics_ok(s)) {
        failed(s, IOTC_REG_WHY_TOO_LARGE, "topic");
        return IOTC_E_TOO_LARGE;
    }
    s->sub.filter = s->topic;
    s->sub.on_message = on_config;
    s->sub.ctx = s;

    s->m.name = "cfg_simple";
    s->m.on_connected = on_connected;
    s->m.on_disconnected = on_disconnected;
    s->m.on_event = on_event;
    s->m.on_step = on_step;
    status = iotc_attach(c, &s->m);
    if (status != IOTC_OK) {
        return status;
    }
    cfg_simple_restore(s);   /* the domains kept before the restart (CFG-6) */
    return IOTC_OK;
}
