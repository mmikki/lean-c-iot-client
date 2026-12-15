/*
 * Configuration domains (CFG-1 to CFG-5): a domain arrives on
 * c2d/{serial}/config/{domain} while registered; its handler checks it
 * whole, then applies it, now or from the next connection; a domain no
 * handler owns is refused as unknown. Each is acknowledged on
 * d2c/{serial}/config/{domain}/ack, QoS 0: the cloud sends it again until
 * it has the acknowledgement.
 *
 * A domain arrives inside the client's read, where nothing can be sent, and
 * its payload is valid only there: it is handled at once, and its
 * acknowledgement waits for the module's step. A domain applied is kept
 * through the PAL first, and applied again at the next start (store.c).
 */
#include <string.h>

#include "cfg_simple_private.h"

/* After a full send queue. */
#define REG_RETRY_MS 100U

static const char *const result_names[] = { "applied", "applied_next_connection", "refused" };

/* common.schema.json, domainVersion: ^[A-Za-z0-9._:+=-]{1,64}$ */
static bool version_ok(const char *s, size_t len)
{
    if (len == 0U || len > IOTC_CFG_SIMPLE_VERSION_MAX) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char ch = s[i];
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
              strchr("._:+=-", ch) != NULL)) {
            return false;
        }
    }
    return true;
}

/* Logged, told to the application, and its acknowledgement queued. */
static void handled(iotc_cfg_simple_t *r, const char *domain, const char *version, iotc_cfg_result_t result,
                    const char *reason)
{
    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[2] = {
            IOTC_F_STR(IOTC_KEY_DOMAIN, domain),
            IOTC_F_NAME(IOTC_KEY_CFG_RESULT, (uint32_t)result),
        };

        iotc_log(r->c, result == IOTC_CFG_REFUSED ? IOTC_LOG_WARN : IOTC_LOG_INFO, IOTC_LOG_CFG_HANDLED, f, 2);
    }
    if (r->cfg.on_event != NULL) {
        iotc_cfg_event_t e;

        memset(&e, 0, sizeof(e));
        e.domain = domain;
        e.version = version;
        e.result = result;
        e.reason = reason;
        r->cfg.on_event(r->cfg.event_ctx, &e);
    }
    if (r->n_acks == IOTC_CFG_SIMPLE_ACK_QUEUE) {
        cfg_simple_ignored(r, IOTC_REG_WHY_ACKS_FULL);   /* the cloud sends the domain again */
        return;
    }
    iotc_cfg_ack_t *a = &r->acks[r->n_acks++];
    memcpy(a->domain, domain, strlen(domain) + 1U);
    memcpy(a->version, version, strlen(version) + 1U);
    a->result = result;
    a->reason = reason;
    if (r->n_acks == 1U) {
        r->ack_ms = iotc_module_now(r->c);
    }
}

iotc_status_t cfg_simple_take(iotc_cfg_simple_t *r, const char *domain, const uint8_t *payload, size_t payload_len,
                            cfg_simple_taken_t *t)
{
    iotc_json_t j;
    iotc_json_t settings;
    uint32_t v = 0;
    const char *s;
    size_t len;
    iotc_cfg_when_t when = IOTC_CFG_NOW;

    t->index = -1;
    t->reason = NULL;
    t->result = IOTC_CFG_REFUSED;
    /* The version, which the acknowledgement reports: without it, nothing
     * can be answered. */
    if (iotc_json_parse(&j, (const char *)payload, payload_len) != IOTC_OK ||
        iotc_json_get_str(&j, "version", &s, &len) != IOTC_OK || !version_ok(s, len)) {
        return IOTC_E_FORMAT;
    }
    memcpy(t->version, s, len);
    t->version[len] = '\0';

    if (iotc_json_get_u32(&j, "v", &v) != IOTC_OK || v != 1U || iotc_json_get_obj(&j, "settings", &settings) != IOTC_OK) {
        t->reason = "not a configuration domain";
        return IOTC_OK;
    }
    for (size_t i = 0; i < CFG_SIMPLE_OWN_DOMAINS + r->cfg.n_domains; i++) {
        void *ctx;
        const iotc_cfg_domain_t *d = cfg_simple_domain(r, i, &ctx);

        if (strcmp(d->name, domain) != 0) {
            continue;
        }
        t->index = (int)i;
        /* Checked whole, then applied (CFG-2). */
        if (d->check(ctx, &settings, &when, &t->reason) != IOTC_OK) {
            t->reason = t->reason != NULL ? t->reason : "refused";
            return IOTC_OK;
        }
        d->apply(ctx, &settings, t->version);
        t->result = when == IOTC_CFG_NOW ? IOTC_CFG_APPLIED : IOTC_CFG_APPLIED_NEXT_CONNECTION;
        return IOTC_OK;
    }
    t->reason = "unknown domain";
    return IOTC_OK;
}

void cfg_simple_on_config(iotc_cfg_simple_t *r, const iotc_rx_msg_t *m)
{
    char domain[IOTC_CFG_SIMPLE_NAME_MAX + 1];
    size_t prefix = strlen(r->topic) - 1U;   /* c2d/{serial}/config/ */
    size_t name_len = m->topic_len - prefix;
    cfg_simple_taken_t t;

    if (!iotc_module_gate_open(r->c)) {
        cfg_simple_ignored(r, IOTC_REG_WHY_NOT_REGISTERED);   /* before the registration is stored: section 5.2 */
        return;
    }
    /* The domain's name, which the acknowledgement's topic repeats. */
    if (name_len > IOTC_CFG_SIMPLE_NAME_MAX) {
        cfg_simple_ignored(r, IOTC_REG_WHY_INVALID);
        return;
    }
    memcpy(domain, m->topic + prefix, name_len);
    domain[name_len] = '\0';
    if (!cfg_simple_name_ok(domain) || cfg_simple_take(r, domain, m->payload, m->payload_len, &t) != IOTC_OK) {
        cfg_simple_ignored(r, IOTC_REG_WHY_INVALID);
        return;
    }
    if (t.result != IOTC_CFG_REFUSED) {
        size_t i = (size_t)t.index;

        /* Kept before it is acknowledged (CFG-6); not again for the
         * version already kept, which a lost acknowledgement sends again. */
        if (!r->kept[i] || strcmp(r->version[i], t.version) != 0) {
            cfg_simple_keep(r, i, m->payload, m->payload_len);
        }
        memcpy(r->version[i], t.version, strlen(t.version) + 1U);   /* for the next registration (CFG-4) */
    }
    handled(r, domain, t.version, t.result, t.reason);
}

/* d2c/{serial}/config/{domain}/ack */
static size_t ack_topic(const iotc_cfg_simple_t *r, const char *domain, char *buf)
{
    const char *serial = iotc_serial(r->c);
    size_t a = strlen(serial);
    size_t b = strlen(domain);

    memcpy(buf, "d2c/", 4U);
    memcpy(buf + 4U, serial, a);
    memcpy(buf + 4U + a, "/config/", 8U);
    memcpy(buf + 12U + a, domain, b);
    memcpy(buf + 12U + a + b, "/ack", 4U);
    buf[16U + a + b] = '\0';
    return 16U + a + b;
}

void cfg_simple_send_acks(iotc_cfg_simple_t *r, uint32_t now)
{
    while (r->n_acks != 0U) {
        const iotc_cfg_ack_t *a = &r->acks[0];
        char topic[IOTC_SERIAL_MAX + IOTC_CFG_SIMPLE_NAME_MAX + sizeof("d2c//config//ack")];
        iotc_json_writer_t w;
        iotc_msg_t msg;
        size_t len = 0;
        iotc_status_t status;

        /* The module's buffer, one acknowledgement at a time. */
        iotc_json_begin(&w, r->payload, sizeof(r->payload));
        iotc_json_u32(&w, "v", 1U);
        iotc_json_str(&w, "version", a->version);
        iotc_json_str(&w, "result", result_names[a->result]);
        if (a->result == IOTC_CFG_REFUSED) {
            size_t n = strlen(a->reason);
            iotc_json_strn(&w, "reason", a->reason, n > IOTC_REG_REASON_MAX ? IOTC_REG_REASON_MAX : n);
        }
        status = iotc_json_finish(&w, &len);
        if (status == IOTC_OK) {
            memset(&msg, 0, sizeof(msg));
            msg.topic = topic;
            msg.topic_len = (uint16_t)ack_topic(r, a->domain, topic);
            msg.payload = (const uint8_t *)r->payload;
            msg.payload_len = len;
            status = iotc_module_publish(r->c, &r->m, &msg, NULL);
            if (status == IOTC_E_FULL) {
                r->ack_ms = now + REG_RETRY_MS;   /* no room now */
                return;
            }
        }
        if (status != IOTC_OK) {
            cfg_simple_ignored(r, IOTC_REG_WHY_TOO_LARGE);   /* can't go: the cloud sends the domain again */
        }
        r->n_acks--;
        memmove(&r->acks[0], &r->acks[1], r->n_acks * sizeof(r->acks[0]));
    }
}
