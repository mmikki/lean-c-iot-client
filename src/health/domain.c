/*
 * The health report's interval, set by the cloud (HLT-5): the domain
 * `health` of the reconciled configuration model. docs/api-design.md,
 * section 48.9.
 */
#include <string.h>

#include "iotc/iotc_health_recon.h"
#include "recon_cbor.h"

/* The interval that content sets, the application's if it sets none; 0 if
 * it isn't valid: another setting, or out of range. */
static uint32_t interval_of(const iotc_health_t *h, const uint8_t *content, size_t len)
{
    const recon_span_t map = { content, len };
    recon_span_t it;
    recon_span_t v;
    uint64_t pairs;
    uint64_t n;

    if (!recon_cbor_map(map, &pairs, &it)) {
        return 0;
    }
    if (pairs == 0U) {
        return h->cfg.interval_s;
    }
    if (pairs != 1U || !recon_cbor_get(map, "interval_s", &v) || !recon_cbor_uint(v, &n) ||
        n < IOTC_HEALTH_INTERVAL_MIN_S || n > IOTC_HEALTH_INTERVAL_MAX_S) {
        return 0;
    }
    return (uint32_t)n;
}

// cppcheck-suppress constParameterCallback ; the domain's handler type
static bool valid(void *ctx, uint32_t schema, const uint8_t *content, size_t len)
{
    return schema == 1U && interval_of(ctx, content, len) != 0U;
}

static void apply(void *ctx, const uint8_t *content, size_t len)
{
    iotc_health_t *h = ctx;
    uint32_t interval_s = interval_of(h, content, len);

    if (interval_s != 0U) {   /* valid() has taken it */
        h->interval_s = interval_s;
    }
}

iotc_recon_domain_t iotc_health_recon_domain(iotc_health_t *h)
{
    const iotc_recon_domain_t d = { "health", 1, valid, apply, NULL, NULL, 0, h };

    return d;
}
