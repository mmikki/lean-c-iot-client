/*
 * The client's own configuration domains (CFG-8): debug, the log levels at
 * run time, and mqtt, the keep-alive and the backoff from the next
 * connection. Each is the whole of its settings: what it leaves out goes
 * back to the default. api/schemas/simple/domains/ has their schemas.
 */
#include <string.h>

#include "cfg_simple_private.h"

/* --- debug ------------------------------------------------------------------------ */

/* The log contract's modules, by name (pal/include/iotc_log_ids.h). */
#define MODULE_(sym, num, name) { num, name },
static const struct {
    uint8_t id;
    const char *name;
} log_modules[] = { IOTC_LOG_MODULES(MODULE_) };
#undef MODULE_

static const char *const level_names[] = { "off", "error", "warn", "info", "debug" };

static bool is(const char *s, size_t len, const char *expected)
{
    return len == strlen(expected) && memcmp(s, expected, len) == 0;
}

/* The levels the domain sets: one for each log module, from its own name,
 * else "default", else the build's (IOTC_LOG_LEVEL). */
typedef struct {
    int level[IOTC_LOG_MODULE_SLOTS];
    bool set[IOTC_LOG_MODULE_SLOTS];
    int fallback;
    const char *reason;
} levels_t;

static iotc_status_t one_level(void *ctx, const char *key, size_t key_len, const iotc_json_t *value,
                               iotc_json_type_t type)
{
    levels_t *l = ctx;
    int level = -2;

    if (type == IOTC_JSON_STRING) {
        for (size_t i = 0; i < sizeof(level_names) / sizeof(level_names[0]); i++) {
            if (is(value->buf, value->len, level_names[i])) {
                level = (int)i - 1;   /* off is IOTC_LOG_LEVEL_OFF, -1 */
            }
        }
    }
    if (level == -2) {
        l->reason = "not a log level";
        return IOTC_E_FORMAT;
    }
    if (is(key, key_len, "default")) {
        l->fallback = level;
        return IOTC_OK;
    }
    for (size_t i = 0; i < sizeof(log_modules) / sizeof(log_modules[0]); i++) {
        if (is(key, key_len, log_modules[i].name) && log_modules[i].id < IOTC_LOG_MODULE_SLOTS) {
            l->level[log_modules[i].id] = level;
            l->set[log_modules[i].id] = true;
            return IOTC_OK;
        }
    }
    l->reason = "unknown log module";
    return IOTC_E_FORMAT;
}

static iotc_status_t debug_member(void *ctx, const char *key, size_t key_len, const iotc_json_t *value,
                                  iotc_json_type_t type)
{
    levels_t *l = ctx;

    if (!is(key, key_len, "level") || type != IOTC_JSON_OBJECT) {
        l->reason = "unknown setting";
        return IOTC_E_FORMAT;
    }
    return iotc_json_each(value, one_level, l);
}

static iotc_status_t debug_read(const iotc_json_t *settings, levels_t *l)
{
    memset(l, 0, sizeof(*l));
    l->fallback = IOTC_LOG_LEVEL;
    l->reason = "not a debug domain";
    return iotc_json_each(settings, debug_member, l);
}

static iotc_status_t debug_check(void *ctx, const iotc_json_t *settings, iotc_cfg_when_t *when, const char **reason)
{
    levels_t l;
    iotc_status_t status = debug_read(settings, &l);

    (void)ctx;
    *when = IOTC_CFG_NOW;
    if (status != IOTC_OK) {
        *reason = l.reason;
    }
    return status;
}

static void debug_apply(void *ctx, const iotc_json_t *settings, const char *version)
{
    iotc_cfg_simple_t *r = ctx;
    levels_t l;

    (void)version;
    (void)debug_read(settings, &l);   /* check() has accepted it */
    (void)iotc_module_log_level(r->c, 0, l.fallback);
    for (uint8_t i = 1; i < IOTC_LOG_MODULE_SLOTS; i++) {
        if (l.set[i]) {
            (void)iotc_module_log_level(r->c, i, l.level[i]);
        }
    }
}

/* --- mqtt ----------------------------------------------------------------------------- */

// cppcheck-suppress constParameterCallback ; iotc_json_member_fn
static iotc_status_t only_known(void *ctx, const char *key, size_t key_len, const iotc_json_t *value,
                                iotc_json_type_t type)
{
    const char *const *known = (const char *const *)ctx;

    (void)value;
    (void)type;
    for (size_t i = 0; known[i] != NULL; i++) {
        if (is(key, key_len, known[i])) {
            return IOTC_OK;
        }
    }
    return IOTC_E_FORMAT;
}

/* A setting within [min, max], or the default when left out. */
static bool within(const iotc_json_t *j, const char *path, uint32_t min, uint32_t max, uint32_t *out)
{
    uint32_t v;
    iotc_status_t status = iotc_json_get_u32(j, path, &v);

    if (status == IOTC_E_NOT_FOUND) {
        return true;
    }
    if (status != IOTC_OK || v < min || v > max) {
        return false;
    }
    *out = v;
    return true;
}

static iotc_status_t mqtt_read(const iotc_cfg_simple_t *r, const iotc_json_t *settings, iotc_mqtt_settings_t *s,
                               const char **reason)
{
    static const char *top[] = { "keep_alive_s", "backoff", NULL };
    static const char *backoff[] = { "base_ms", "max_ms", "refused_ms", "refused_max_ms", NULL };
    iotc_json_t b;
    uint32_t keep_alive;
    iotc_status_t status;

    *s = r->builtin;
    keep_alive = s->keep_alive_s;
    if (iotc_json_each(settings, only_known, (void *)top) != IOTC_OK) {
        *reason = "unknown setting";
        return IOTC_E_FORMAT;
    }
    status = iotc_json_get_obj(settings, "backoff", &b);
    if (status == IOTC_E_FORMAT || (status == IOTC_OK && iotc_json_each(&b, only_known, (void *)backoff) != IOTC_OK)) {
        *reason = "unknown setting";
        return IOTC_E_FORMAT;
    }
    /* The schema's limits (simple/domains/mqtt.schema.json). */
    if (!within(settings, "keep_alive_s", 30U, 1200U, &keep_alive) ||
        !within(settings, "backoff.base_ms", 100U, 60000U, &s->backoff.base_ms) ||
        !within(settings, "backoff.max_ms", 1000U, 3600000U, &s->backoff.max_ms) ||
        !within(settings, "backoff.refused_ms", 60000U, 86400000U, &s->backoff.refused_ms) ||
        !within(settings, "backoff.refused_max_ms", 60000U, IOTC_REFUSED_CAP_MS, &s->backoff.refused_max_ms)) {
        *reason = "out of range";
        return IOTC_E_FORMAT;
    }
    s->keep_alive_s = (uint16_t)keep_alive;
    if (s->backoff.base_ms > s->backoff.max_ms) {
        *reason = "base_ms over max_ms";
        return IOTC_E_FORMAT;
    }
    if (s->backoff.refused_ms > s->backoff.refused_max_ms) {
        *reason = "refused_ms over refused_max_ms";
        return IOTC_E_FORMAT;
    }
    if (iotc_module_check_mqtt(r->c, s) != IOTC_OK) {
        *reason = "outside the profile's limits";
        return IOTC_E_FORMAT;
    }
    return IOTC_OK;
}

// cppcheck-suppress constParameterCallback ; iotc_cfg_domain_t's check()
static iotc_status_t mqtt_check(void *ctx, const iotc_json_t *settings, iotc_cfg_when_t *when, const char **reason)
{
    iotc_mqtt_settings_t s;

    *when = IOTC_CFG_NEXT_CONNECTION;   /* CFG-3 */
    return mqtt_read(ctx, settings, &s, reason);
}

static void mqtt_apply(void *ctx, const iotc_json_t *settings, const char *version)
{
    iotc_cfg_simple_t *r = ctx;
    iotc_mqtt_settings_t s;
    const char *reason;

    (void)version;
    if (mqtt_read(r, settings, &s, &reason) == IOTC_OK) {   /* check() has accepted it */
        (void)iotc_module_set_mqtt(r->c, &s);
    }
}

/* --- The table ------------------------------------------------------------------------ */

const iotc_cfg_domain_t cfg_simple_own_domains[CFG_SIMPLE_OWN_DOMAINS] = {
    { "debug", debug_check, debug_apply, NULL, true },   /* a restart ends a flood of logs (CFG-6) */
    { "mqtt", mqtt_check, mqtt_apply, NULL, false },
};

const iotc_cfg_domain_t *cfg_simple_domain(iotc_cfg_simple_t *r, size_t i, void **ctx)
{
    if (i < CFG_SIMPLE_OWN_DOMAINS) {
        *ctx = r;   /* the client's own take the module */
        return &cfg_simple_own_domains[i];
    }
    *ctx = r->cfg.domains[i - CFG_SIMPLE_OWN_DOMAINS].ctx;
    return &r->cfg.domains[i - CFG_SIMPLE_OWN_DOMAINS];
}
