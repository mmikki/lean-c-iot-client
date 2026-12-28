/* The compact log record: iotc_log_compact.h describes it. No printf, so a
 * small PAL needn't link one. */
#include "iotc_log_compact.h"

#include <stdbool.h>

typedef struct {
    char *buf;
    size_t len;
    size_t limit;   /* the most it may write: room for the NUL is kept */
} out_t;

static bool put(out_t *o, char ch)
{
    if (o->len >= o->limit) {
        return false;
    }
    o->buf[o->len++] = ch;
    return true;
}

static bool put_u32(out_t *o, uint32_t v)
{
    char d[10];
    unsigned int n = 0;

    do {
        d[n++] = (char)('0' + (v % 10U));
        v /= 10U;
    } while (v != 0U);
    while (n != 0U) {
        if (!put(o, d[--n])) {
            return false;
        }
    }
    return true;
}

static bool put_str(out_t *o, const char *s, size_t len)
{
    static const char hex[] = "0123456789abcdef";

    if (!put(o, '"')) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)s[i];
        bool ok;

        if (ch == '"' || ch == '\\') {
            ok = put(o, '\\') && put(o, (char)ch);
        } else if (ch < 0x20U || ch >= 0x7fU) {
            ok = put(o, '\\') && put(o, 'x') && put(o, hex[ch >> 4]) && put(o, hex[ch & 0x0fU]);
        } else {
            ok = put(o, (char)ch);
        }
        if (!ok) {
            return false;
        }
    }
    return put(o, '"');
}

static bool put_field(out_t *o, const iotc_log_field_t *f)
{
    if (!put(o, ' ') || !put_u32(o, f->key) || !put(o, '=')) {
        return false;
    }
    switch ((iotc_log_field_type_t)f->type) {
    case IOTC_FIELD_U32:
    case IOTC_FIELD_NAME:
        return put_u32(o, f->v.u32);
    case IOTC_FIELD_I32:
        if (f->v.i32 < 0) {
            /* As unsigned, so INT32_MIN has a magnitude. */
            return put(o, '-') && put_u32(o, 0U - (uint32_t)f->v.i32);
        }
        return put_u32(o, (uint32_t)f->v.i32);
    case IOTC_FIELD_BOOL:
        return put(o, f->v.b ? 't' : 'f');
    case IOTC_FIELD_STR:
        return put_str(o, f->v.str.s != NULL ? f->v.str.s : "", f->v.str.s != NULL ? f->v.str.len : 0U);
    }
    return false;
}

size_t iotc_log_compact(char *buf, size_t cap, const iotc_log_event_t *e)
{
    static const char levels[] = { 'E', 'W', 'I', 'D' };
    static const char hex[] = "0123456789ABCDEF";
    out_t o;
    char level = '?';
    size_t prev;

    if (cap < IOTC_LOG_COMPACT_MIN) {
        if (cap != 0U) {
            buf[0] = '\0';
        }
        return 0;
    }
    o.buf = buf;
    o.len = 0;
    o.limit = cap - 1U;
    if ((unsigned int)e->level < sizeof(levels)) {
        level = levels[e->level];
    }
    (void)put(&o, '~');
    (void)put(&o, level);
    (void)put(&o, ' ');
    for (unsigned int i = 0; i < 4U; i++) {
        (void)put(&o, hex[(e->id >> (12U - 4U * i)) & 0x0fU]);
    }
    prev = o.len;   /* the header always leaves room for " +" */
    for (uint8_t i = 0; i < e->n_fields; i++) {
        size_t before = o.len;

        if (!put_field(&o, &e->fields[i])) {
            /* Leave it out, and the one before if " +" needs its room:
             * a field takes at least four bytes. */
            o.len = before + 2U <= o.limit ? before : prev;
            buf[o.len++] = ' ';
            buf[o.len++] = '+';
            break;
        }
        prev = before;
    }
    buf[o.len] = '\0';
    return o.len;
}
