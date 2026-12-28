/*
 * The JSON writer (REG-11): writes one object into a fixed buffer, escaping
 * strings, with no snprintf. The first overflow sets `failed`, after which
 * nothing more is written, so callers check only iotc_json_finish().
 * docs/api-design.md, section 6.
 */
#include <string.h>

#include "iotc/iotc_json.h"

/* has_member and is_array have one bit for each depth. */
#if IOTC_JSON_DEPTH_MAX > 31
#error "IOTC_JSON_DEPTH_MAX is at most 31"
#endif

/* Room for the top-level object's closing brace, reserved from the start,
 * so iotc_json_finish() can always close what was written. */
#define CLOSE_RESERVE 1U

static void put(iotc_json_writer_t *w, const char *s, size_t n)
{
    if (w->failed) {
        return;
    }
    if (n > w->cap - CLOSE_RESERVE - w->len) {
        w->failed = true;
        return;
    }
    memcpy(w->buf + w->len, s, n);
    w->len += n;
}

static void put_char(iotc_json_writer_t *w, char c)
{
    put(w, &c, 1U);
}

/* A string, quoted and escaped. Bytes from 0x80 up pass through: the
 * caller gives UTF-8. */
static void put_string(iotc_json_writer_t *w, const char *s, size_t n)
{
    static const char hex[] = "0123456789abcdef";
    put_char(w, '"');
    for (size_t i = 0; i < n && !w->failed; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"': put(w, "\\\"", 2U); break;
        case '\\': put(w, "\\\\", 2U); break;
        case '\n': put(w, "\\n", 2U); break;
        case '\r': put(w, "\\r", 2U); break;
        case '\t': put(w, "\\t", 2U); break;
        default:
            if (c < 0x20U) {
                char u[6] = { '\\', 'u', '0', '0', hex[c >> 4], hex[c & 0x0FU] };
                put(w, u, sizeof(u));
            } else {
                put_char(w, (char)c);
            }
            break;
        }
    }
    put_char(w, '"');
}

/* A member's start: the comma if needed, then "key": unless it is an
 * array's item. */
static void put_key(iotc_json_writer_t *w, const char *key)
{
    uint32_t bit = (uint32_t)1U << w->depth;
    if ((key == NULL) != ((w->is_array & bit) != 0U)) {
        w->failed = true;
        return;
    }
    if ((w->has_member & bit) != 0U) {
        put_char(w, ',');
    }
    w->has_member |= bit;
    if (key != NULL) {
        put_string(w, key, strlen(key));
        put_char(w, ':');
    }
}

void iotc_json_begin(iotc_json_writer_t *w, char *buf, size_t cap)
{
    w->buf = buf;
    w->cap = cap;
    w->len = 0;
    w->depth = 0;
    w->has_member = 0;
    w->is_array = 0;
    w->failed = cap < 2U;   /* not even room for {} */
    if (!w->failed) {
        put_char(w, '{');
        w->depth = 1;
    }
}

static void open_member(iotc_json_writer_t *w, const char *key, bool array)
{
    if (w->depth >= IOTC_JSON_DEPTH_MAX) {
        w->failed = true;
        return;
    }
    put_key(w, key);
    put_char(w, array ? '[' : '{');
    w->depth++;
    w->has_member &= ~((uint32_t)1U << w->depth);
    w->is_array &= ~((uint32_t)1U << w->depth);
    w->is_array |= array ? (uint32_t)1U << w->depth : 0U;
}

void iotc_json_obj(iotc_json_writer_t *w, const char *key)
{
    open_member(w, key, false);
}

void iotc_json_arr(iotc_json_writer_t *w, const char *key)
{
    open_member(w, key, true);
}

void iotc_json_end(iotc_json_writer_t *w)
{
    if (w->depth <= 1U) {
        w->failed = true;   /* nothing to close: the caller's bug */
        return;
    }
    put_char(w, (w->is_array & ((uint32_t)1U << w->depth)) != 0U ? ']' : '}');
    w->depth--;
}

void iotc_json_strn(iotc_json_writer_t *w, const char *key, const char *value, size_t len)
{
    put_key(w, key);
    put_string(w, value, len);
}

void iotc_json_str(iotc_json_writer_t *w, const char *key, const char *value)
{
    iotc_json_strn(w, key, value, strlen(value));
}

static void put_number(iotc_json_writer_t *w, const char *key, bool minus, uint32_t value)
{
    char digits[11];
    size_t n = 0;
    do {
        digits[sizeof(digits) - 1U - n] = (char)('0' + (value % 10U));
        value /= 10U;
        n++;
    } while (value != 0U);
    if (minus) {
        digits[sizeof(digits) - 1U - n] = '-';
        n++;
    }
    put_key(w, key);
    put(w, digits + sizeof(digits) - n, n);
}

void iotc_json_u32(iotc_json_writer_t *w, const char *key, uint32_t value)
{
    put_number(w, key, false, value);
}

void iotc_json_i32(iotc_json_writer_t *w, const char *key, int32_t value)
{
    /* INT32_MIN has no positive counterpart: negated as unsigned. */
    put_number(w, key, value < 0, value < 0 ? 0U - (uint32_t)value : (uint32_t)value);
}

void iotc_json_bool(iotc_json_writer_t *w, const char *key, bool value)
{
    put_key(w, key);
    if (value) {
        put(w, "true", 4U);
    } else {
        put(w, "false", 5U);
    }
}

iotc_status_t iotc_json_status(const iotc_json_writer_t *w)
{
    return w->failed ? IOTC_E_TOO_LARGE : IOTC_OK;
}

bool iotc_json_empty(const iotc_json_writer_t *w)
{
    return (w->has_member & ((uint32_t)1U << w->depth)) == 0U;
}

iotc_status_t iotc_json_finish(iotc_json_writer_t *w, size_t *len)
{
    if (w->failed) {
        return IOTC_E_TOO_LARGE;
    }
    if (w->depth != 1U) {
        return IOTC_E_STATE;
    }
    /* The reserved byte: always room. */
    w->buf[w->len++] = '}';
    w->depth = 0;
    *len = w->len;
    return IOTC_OK;
}
