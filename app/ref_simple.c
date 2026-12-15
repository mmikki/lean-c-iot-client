/*
 * iotc-ref-simple's configuration (app/ref.h): the simple model, for
 * teaching (iotc_cfg_simple.h, CFG-1 to CFG-10). With --register, its
 * domain "telemetry", {"enabled": true, "interval_s": N} in JSON, on
 * c2d/{serial}/config/telemetry; each domain handled logs app.config.
 * --state-dir keeps the domains applied, every one but debug (CFG-6).
 */
#include <string.h>

#include "iotc/iotc_cfg_simple.h"
#include "ref.h"

const char *const ref_model_name = "simple";

static iotc_cfg_simple_t simple;

static iotc_status_t only_known(void *ctx, const char *key, size_t key_len, const iotc_json_t *value,
                                iotc_json_type_t type)
{
    (void)ctx;
    (void)value;
    (void)type;
    if ((key_len == 7U && memcmp(key, "enabled", 7U) == 0) || (key_len == 10U && memcmp(key, "interval_s", 10U) == 0)) {
        return IOTC_OK;
    }
    return IOTC_E_FORMAT;
}

/* The telemetry domain: the whole of its settings (CFG-10). A domain
 * without "enabled" turns it off, and one that enables it gives the
 * interval too, as nothing falls back to a default. */
static bool telemetry_read(const iotc_json_t *settings, uint32_t *ms, const char **reason)
{
    bool enabled = false;
    uint32_t interval_s = 0;
    iotc_status_t e = iotc_json_get_bool(settings, "enabled", &enabled);
    iotc_status_t i = iotc_json_get_u32(settings, "interval_s", &interval_s);

    if (iotc_json_each(settings, only_known, NULL) != IOTC_OK) {
        *reason = "unknown setting";
        return false;
    }
    if ((e != IOTC_OK && e != IOTC_E_NOT_FOUND) || (i != IOTC_OK && i != IOTC_E_NOT_FOUND) ||
        (i == IOTC_OK && (interval_s < REF_INTERVAL_MIN_S || interval_s > REF_INTERVAL_MAX_S))) {
        *reason = "interval_s is 1 to 86400, enabled true or false";
        return false;
    }
    if (enabled && i != IOTC_OK) {
        *reason = "interval_s is needed when enabled";
        return false;
    }
    *ms = enabled ? interval_s * 1000U : 0U;
    return true;
}

static iotc_status_t telemetry_check(void *ctx, const iotc_json_t *settings, iotc_cfg_when_t *when,
                                     const char **reason)
{
    uint32_t ms;

    (void)ctx;
    *when = IOTC_CFG_NOW;
    return telemetry_read(settings, &ms, reason) ? IOTC_OK : IOTC_E_FORMAT;
}

static void telemetry_apply(void *ctx, const iotc_json_t *settings, const char *version)
{
    const char *reason;

    (void)ctx;
    (void)version;
    (void)telemetry_read(settings, &every, &reason);
}

static void on_cfg_event(void *ctx, const iotc_cfg_event_t *e)
{
    (void)ctx;
    app_log(e->result == IOTC_CFG_REFUSED ? "warn" : "info", "config",
            "\"domain\":\"%s\",\"version\":\"%s\",\"result\":%d,\"every_ms\":%u,\"restored\":%s", e->domain,
            e->version, (int)e->result, every, e->restored ? "true" : "false");
}

const char *ref_model_options(bool state_dir, bool forwarder)
{
    (void)state_dir;   /* without it, each start is on the defaults */
    return forwarder ? "--forwarder: iotc-ref only, in the reconciled model" : NULL;
}

iotc_status_t ref_model_start(const void *fwd)
{
    static const iotc_cfg_domain_t domains[] = { { "telemetry", telemetry_check, telemetry_apply, NULL, false } };
    iotc_cfg_simple_config_t sc;

    (void)fwd;
    memset(&sc, 0, sizeof(sc));
    sc.domains = domains;
    sc.n_domains = 1;
    sc.on_event = on_cfg_event;
    return iotc_cfg_simple_init(&simple, &client, &sc);
}

iotc_reg_model_t ref_model_hook(void)
{
    return iotc_cfg_simple_model(&simple);
}
