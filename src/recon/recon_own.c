/*
 * The client's own reconciled domains (recon_own.h): debug, the log
 * levels at run time, and mqtt, the keep-alive and the backoff from the
 * next connection. The same settings and limits as the simple model's
 * (src/reg/domains.c; CFG-8), as a CBOR map: api/schemas/recon/domains/
 * has their schemas. Each is the whole of its settings: what it leaves
 * out is at its built-in value, and the empty map is all of them.
 */
#include <string.h>

#include "iotc/iotc_private.h"
#include "iotc/iotc_recon.h"
#include "iotc_log_ids.h"
#include "recon_cbor.h"
#include "recon_own.h"

static bool is(recon_span_t text, const char *expected)
{
    return text.len == strlen(expected) && memcmp(text.p, expected, text.len) == 0;
}

/* --- debug ------------------------------------------------------------------------ */

/* The log contract's modules, by name (pal/include/iotc_log_ids.h). */
#define MODULE_(sym, num, name) { num, name },
static const struct {
    uint8_t id;
    const char *name;
} log_modules[] = { IOTC_LOG_MODULES(MODULE_) };
#undef MODULE_

static const char *const level_names[] = { "off", "error", "warn", "info", "debug" };

typedef struct {
    int level[IOTC_LOG_MODULE_SLOTS];
    bool set[IOTC_LOG_MODULE_SLOTS];
    int fallback;
} levels_t;

/* One "module": "level" pair of the level map. */
static bool one_level(levels_t *l, recon_span_t key, recon_span_t value)
{
    recon_span_t k, v;
    int level = -2;

    if (!recon_cbor_bytes(key, RECON_CBOR_TSTR, &k) || !recon_cbor_bytes(value, RECON_CBOR_TSTR, &v)) {
        return false;
    }
    for (size_t i = 0; i < sizeof(level_names) / sizeof(level_names[0]); i++) {
        if (is(v, level_names[i])) {
            level = (int)i - 1;   /* off is IOTC_LOG_LEVEL_OFF, -1 */
        }
    }
    if (level == -2) {
        return false;   /* not a log level */
    }
    if (is(k, "default")) {
        l->fallback = level;
        return true;
    }
    for (size_t i = 0; i < sizeof(log_modules) / sizeof(log_modules[0]); i++) {
        if (is(k, log_modules[i].name) && log_modules[i].id < IOTC_LOG_MODULE_SLOTS) {
            l->level[log_modules[i].id] = level;
            l->set[log_modules[i].id] = true;
            return true;
        }
    }
    return false;   /* an unknown log module */
}

/* {} or {"level": {"default": "info", "reg": "debug", ...}}. */
static bool debug_read(const uint8_t *content, size_t len, levels_t *l)
{
    recon_span_t map = { content, len };
    recon_span_t levels, it;
    uint64_t pairs;

    memset(l, 0, sizeof(*l));
    l->fallback = IOTC_LOG_LEVEL;
    if (!recon_cbor_map(map, &pairs, &it) || pairs > 1U) {
        return false;   /* a map, with nothing but the level map */
    }
    if (pairs == 0U) {
        return true;
    }
    if (!recon_cbor_get(map, "level", &levels) || !recon_cbor_map(levels, &pairs, &it)) {
        return false;
    }
    for (uint64_t i = 0; i < pairs; i++) {
        recon_span_t key = it;

        if (!recon_cbor_next(&it) || !one_level(l, key, it)) {
            return false;
        }
        if (i + 1U < pairs && !recon_cbor_next(&it)) {
            return false;
        }
    }
    return true;
}

static bool debug_valid(void *ctx, uint32_t schema, const uint8_t *content, size_t len)
{
    levels_t l;

    (void)ctx;
    return schema == 1U && debug_read(content, len, &l);
}

static void debug_apply(void *ctx, const uint8_t *content, size_t len)
{
    const iotc_recon_t *r = ctx;
    levels_t l;

    (void)debug_read(content, len, &l);   /* valid() has taken it */
    (void)iotc_module_log_level(r->c, 0, l.fallback);
    for (uint8_t i = 1; i < IOTC_LOG_MODULE_SLOTS; i++) {
        if (l.set[i]) {
            (void)iotc_module_log_level(r->c, i, l.level[i]);
        }
    }
}

/* --- mqtt ----------------------------------------------------------------------------- */

/* A map of the known keys only. */
static bool only(recon_span_t map, const char *const *known)
{
    recon_span_t it, k;
    uint64_t pairs;

    if (!recon_cbor_map(map, &pairs, &it)) {
        return false;
    }
    for (uint64_t i = 0; i < pairs; i++) {
        bool found = false;

        if (!recon_cbor_bytes(it, RECON_CBOR_TSTR, &k)) {
            return false;
        }
        for (size_t n = 0; known[n] != NULL; n++) {
            found = found || is(k, known[n]);
        }
        if (!found || !recon_cbor_next(&it) || (i + 1U < pairs && !recon_cbor_next(&it))) {
            return false;
        }
    }
    return true;
}

/* A setting within [min, max], or its built-in value when left out. */
static bool within(recon_span_t map, const char *key, uint32_t min, uint32_t max, uint32_t *out)
{
    recon_span_t v;
    uint64_t n;

    if (!recon_cbor_get(map, key, &v)) {
        return true;
    }
    if (!recon_cbor_uint(v, &n) || n < min || n > max) {
        return false;
    }
    *out = (uint32_t)n;
    return true;
}

/* {} or {"keep_alive_s": 300, "backoff": {"base_ms", "max_ms", "refused_ms", "refused_max_ms"}}:
 * the simple model's limits (api/schemas/simple/domains/mqtt.schema.json). */
static bool mqtt_read(const iotc_recon_t *r, const uint8_t *content, size_t len, iotc_mqtt_settings_t *s)
{
    static const char *const top[] = { "keep_alive_s", "backoff", NULL };
    static const char *const backoff[] = { "base_ms", "max_ms", "refused_ms", "refused_max_ms", NULL };
    recon_span_t map = { content, len };
    recon_span_t b = { (const uint8_t *)"\xa0", 1 };   /* none: the empty map */
    uint32_t keep_alive;

    *s = r->builtin;
    keep_alive = s->keep_alive_s;
    if (!only(map, top) || (recon_cbor_get(map, "backoff", &b) && !only(b, backoff))) {
        return false;
    }
    if (!within(map, "keep_alive_s", 30U, 1200U, &keep_alive) ||
        !within(b, "base_ms", 100U, 60000U, &s->backoff.base_ms) ||
        !within(b, "max_ms", 1000U, 3600000U, &s->backoff.max_ms) ||
        !within(b, "refused_ms", 60000U, 86400000U, &s->backoff.refused_ms) ||
        !within(b, "refused_max_ms", 60000U, IOTC_REFUSED_CAP_MS, &s->backoff.refused_max_ms)) {
        return false;
    }
    s->keep_alive_s = (uint16_t)keep_alive;
    /* iotc_module_check_mqtt() also refuses refused_ms over refused_max_ms. */
    return s->backoff.base_ms <= s->backoff.max_ms && iotc_module_check_mqtt(r->c, s) == IOTC_OK;
}

// cppcheck-suppress constParameterCallback ; the domain's handler type
static bool mqtt_valid(void *ctx, uint32_t schema, const uint8_t *content, size_t len)
{
    iotc_mqtt_settings_t s;

    return schema == 1U && mqtt_read(ctx, content, len, &s);
}

/* From the next connection (CFG-3's rule). */
static void mqtt_apply(void *ctx, const uint8_t *content, size_t len)
{
    const iotc_recon_t *r = ctx;
    iotc_mqtt_settings_t s;

    if (mqtt_read(r, content, len, &s)) {   /* valid() has taken it */
        (void)iotc_module_set_mqtt(r->c, &s);
    }
}

/* --- The table ------------------------------------------------------------------------ */

const iotc_recon_domain_t recon_own_domains[RECON_OWN_DOMAINS] = {
    { "debug", 1, debug_valid, debug_apply, NULL, NULL, 0, NULL },
    { "mqtt", 1, mqtt_valid, mqtt_apply, NULL, NULL, 0, NULL },
};
