/* The log event as a JSON line: iotc_log_json.h describes it. No printf, so
 * a small PAL needn't link one. */
#include "iotc_log_json.h"

#include <stdbool.h>
#include <string.h>

#include "iotc_log_names.h"

#define TRUNCATED ",\"truncated\":true"

typedef struct {
    char *buf;
    size_t len;
    size_t limit;   /* the most it may write: room for TRUNCATED and the NUL is kept */
    bool full;
} out_t;

static void put(out_t *o, const char *s, size_t n)
{
    if (o->full || n > o->limit - o->len) {
        o->full = true;
        return;
    }
    memcpy(&o->buf[o->len], s, n);
    o->len += n;
}

static void put_str(out_t *o, const char *s, size_t n)
{
    static const char hex[] = "0123456789abcdef";

    put(o, "\"", 1);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        char esc[6] = { '\\', 'u', '0', '0', hex[c >> 4], hex[c & 0xFU] };

        if (c == '"' || c == '\\') {
            esc[1] = (char)c;
            put(o, esc, 2);
        } else if (c == '\n') {
            put(o, "\\n", 2);
        } else if (c < 0x20U) {
            put(o, esc, sizeof(esc));
        } else {
            put(o, &s[i], 1);
        }
    }
    put(o, "\"", 1);
}

static void put_name(out_t *o, const char *s)
{
    put_str(o, s, strlen(s));
}

static void put_num(out_t *o, bool negative, uint32_t v)
{
    char digits[11];
    size_t n = sizeof(digits);

    do {
        digits[--n] = (char)('0' + v % 10U);
        v /= 10U;
    } while (v != 0U);
    if (negative) {
        digits[--n] = '-';
    }
    put(o, &digits[n], sizeof(digits) - n);
}

/* "0x" and the number in hex, digits of it: an event or module with no name. */
static void put_hex(out_t *o, uint32_t v, unsigned int digits)
{
    static const char hex[] = "0123456789ABCDEF";
    char s[8] = { '"', '0', 'x', '\0', '\0', '\0', '\0', '\0' };

    for (unsigned int i = 0; i < digits; i++) {
        s[3U + i] = hex[(v >> (4U * (digits - 1U - i))) & 0xFU];
    }
    s[3U + digits] = '"';
    put(o, s, 4U + digits);
}

static void put_field(out_t *o, const iotc_log_field_t *f)
{
    const char *key = iotc_log_key_name(f->key);
    const char *name;

    put(o, ",", 1);
    if (key != NULL) {
        put_name(o, key);
    } else {
        put(o, "\"k", 2);
        put_num(o, false, f->key);
        put(o, "\"", 1);
    }
    put(o, ":", 1);
    switch (f->type) {
    case IOTC_FIELD_STR:
        put_str(o, f->v.str.s, f->v.str.len);
        break;
    case IOTC_FIELD_BOOL:
        put(o, f->v.b ? "true" : "false", f->v.b ? 4U : 5U);
        break;
    case IOTC_FIELD_I32:
        put_num(o, f->v.i32 < 0, f->v.i32 < 0 ? 0U - (uint32_t)f->v.i32 : (uint32_t)f->v.i32);
        break;
    case IOTC_FIELD_NAME:
        name = iotc_log_value_name(f->key, f->v.u32);
        if (name != NULL) {
            put_name(o, name);
            break;
        }
        put_num(o, false, f->v.u32);   /* a value this build has no name for */
        break;
    default:
        put_num(o, false, f->v.u32);
        break;
    }
}

size_t iotc_log_json(char *buf, size_t cap, const iotc_log_event_t *e)
{
    out_t o = { buf, 0, cap - sizeof(TRUNCATED) - 1U, false };   /* the "}" and the NUL */
    const char *module = iotc_log_module_name((uint8_t)(e->id >> 8));
    const char *event = iotc_log_event_name(e->id);

    put(&o, "{\"level\":", 9);
    put_name(&o, iotc_log_level_name(e->level));
    put(&o, ",\"module\":", 10);
    if (module != NULL) {
        put_name(&o, module);
    } else {
        put_hex(&o, (uint32_t)e->id >> 8, 2);
    }
    put(&o, ",\"event\":", 9);
    if (event != NULL) {
        put_name(&o, event);
    } else {
        put_hex(&o, e->id, 4);
    }
    for (uint8_t i = 0; i < e->n_fields && !o.full; i++) {
        size_t start = o.len;

        put_field(&o, &e->fields[i]);
        if (o.full) {
            o.len = start;
        }
    }
    if (o.full) {
        memcpy(&buf[o.len], TRUNCATED, sizeof(TRUNCATED) - 1U);
        o.len += sizeof(TRUNCATED) - 1U;
    }
    buf[o.len++] = '}';
    buf[o.len] = '\0';
    return o.len;
}
