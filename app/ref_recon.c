/*
 * iotc-ref's configuration (app/ref.h): the reconciled model, the default
 * (iotc_recon.h, docs/config-reconciliation.md). With --register and
 * --state-dir, its domain "telemetry", the same settings as the simple
 * model's in deterministic CBOR, {"enabled": true, "interval_s": N}, kept
 * in --state-dir's records; with --forwarder, the forwarder's rules, fwd
 * (FWD-25); with --health, the health report's interval, health (HLT-5).
 * A new device starts each from the empty map: telemetry off,
 * no rules (FWD-31). Each telemetry content applied logs app.recon_applied.
 */
#include <string.h>

#include "iotc/iotc_health_recon.h"
#include "iotc/iotc_recon.h"
#include "recon_cbor.h"
#include "ref.h"

const char *const ref_model_name = "reconciled";

static iotc_recon_t recon;

/* The same settings as the simple model's, in a CBOR map: nothing else in
 * it, "enabled" a bool, "interval_s" 1 to 86400 and needed when enabled.
 * The map is checked CBOR already, with keys under 24 entries. */
static bool telemetry_read(const uint8_t *content, size_t len, uint32_t *ms)
{
    recon_span_t map = { content, len };
    recon_span_t v;
    uint64_t interval_s = 0;
    bool enabled = false, has_interval = false;
    size_t known = 0;

    if (len == 0U || (content[0] & 0xe0U) != 0xa0U || (content[0] & 0x1fU) > 2U) {
        return false;   /* a map of at most the two settings */
    }
    if (recon_cbor_get(map, "enabled", &v)) {
        if (v.p[0] != 0xf4U && v.p[0] != 0xf5U) {   /* the span runs to the map's end: its first byte */
            return false;
        }
        enabled = v.p[0] == 0xf5U;
        known++;
    }
    if (recon_cbor_get(map, "interval_s", &v)) {
        if (!recon_cbor_uint(v, &interval_s) || interval_s < REF_INTERVAL_MIN_S || interval_s > REF_INTERVAL_MAX_S) {
            return false;
        }
        has_interval = true;
        known++;
    }
    if (known != (size_t)(content[0] & 0x1fU) || (enabled && !has_interval)) {
        return false;   /* an unknown setting, or enabled without its interval */
    }
    *ms = enabled ? (uint32_t)interval_s * 1000U : 0U;
    return true;
}

static bool telemetry_valid(void *ctx, uint32_t schema, const uint8_t *content, size_t len)
{
    uint32_t ms;

    (void)ctx;
    return schema == 1U && telemetry_read(content, len, &ms);
}

static void telemetry_apply(void *ctx, const uint8_t *content, size_t len)
{
    (void)ctx;
    if (!telemetry_read(content, len, &every)) {
        every = 0;   /* can't be: valid() took it */
    }
    app_log("info", "recon_applied", "\"domain\":\"telemetry\",\"every_ms\":%u", every);
}

const char *ref_model_options(bool state_dir, bool forwarder)
{
    (void)forwarder;
    return state_dir ? NULL : "--register needs --state-dir: the reconciled domains are kept (RCN-14)";
}

/* After the forwarder and the health report, whose domains it applies. */
iotc_status_t ref_model_start(const void *fwd)
{
    static iotc_recon_domain_t domains[3] = {
        { "telemetry", 1, telemetry_valid, telemetry_apply, NULL, NULL, 0, NULL },
    };
    iotc_recon_config_t rc;

    memset(&rc, 0, sizeof(rc));
    rc.domains = domains;
    rc.n_domains = 1;
    rc.fallback_span_ms = fallback_span_ms;
    rc.storage_retry_ms = storage_retry_ms;
    if (fwd != NULL) {
        domains[rc.n_domains++] = *(const iotc_recon_domain_t *)fwd;   /* FWD-25 */
    }
    if (health != NULL) {
        domains[rc.n_domains++] = iotc_health_recon_domain(health);
    }
    return iotc_recon_init(&recon, &client, &rc);   /* no verifier: no local edits */
}

iotc_reg_model_t ref_model_hook(void)
{
    return iotc_recon_model(&recon);
}
