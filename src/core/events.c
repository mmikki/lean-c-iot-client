/*
 * Events to the application (api-design.md, section 4.4), and the log
 * events (LOG-2, docs/log-events.md).
 */
#include <string.h>

#include "core.h"

/* Modules first: their state is up to date when the application hears. */
void iotc_emit(iotc_t *c, const iotc_event_t *e)
{
    iotc_modules_event(c, e);
    if (c->cfg.on_event != NULL) {
        c->cfg.on_event(c->cfg.event_ctx, e);
    }
}

void iotc_log(iotc_t *c, iotc_log_level_t level, iotc_log_id_t id, const iotc_log_field_t *fields,
              uint8_t n_fields)
{
    iotc_log_event_t e;
    unsigned int module = (unsigned int)id >> 8;

    if (module < IOTC_LOG_MODULE_SLOTS && (int)level > c->log_level[module]) {
        return;   /* below the module's level at run time (CFG-8) */
    }
    e.level = level;
    e.id = (uint16_t)id;
    e.fields = fields;
    e.n_fields = n_fields;
    pal_log(c->pal, &e);
}

iotc_log_field_t iotc_field_u32(iotc_log_key_t key, uint32_t v)
{
    iotc_log_field_t f;

    memset(&f, 0, sizeof(f));
    f.key = (uint8_t)key;
    f.type = IOTC_FIELD_U32;
    f.v.u32 = v;
    return f;
}

iotc_log_field_t iotc_field_i32(iotc_log_key_t key, int32_t v)
{
    iotc_log_field_t f;

    memset(&f, 0, sizeof(f));
    f.key = (uint8_t)key;
    f.type = IOTC_FIELD_I32;
    f.v.i32 = v;
    return f;
}

iotc_log_field_t iotc_field_str(iotc_log_key_t key, const char *s)
{
    iotc_log_field_t f;

    memset(&f, 0, sizeof(f));
    f.key = (uint8_t)key;
    f.type = IOTC_FIELD_STR;
    f.v.str.s = s;
    f.v.str.len = strlen(s);
    return f;
}

iotc_log_field_t iotc_field_bool(iotc_log_key_t key, bool v)
{
    iotc_log_field_t f;

    memset(&f, 0, sizeof(f));
    f.key = (uint8_t)key;
    f.type = IOTC_FIELD_BOOL;
    f.v.b = v;
    return f;
}

iotc_log_field_t iotc_field_name(iotc_log_key_t key, uint32_t v)
{
    iotc_log_field_t f = iotc_field_u32(key, v);

    f.type = IOTC_FIELD_NAME;
    return f;
}
