/*
 * The JSON reader (REG-12): coreJSON validates a received message once, in
 * place, then finds values by dotted paths, without copies or allocation.
 * Strings are returned as they are in the message, with JSON escapes not
 * decoded. docs/api-design.md, section 6.
 */
#include <string.h>

#include "core_json.h"
#include "iotc/iotc_json.h"

static iotc_json_type_t type_of(JSONTypes_t t)
{
    switch (t) {
    case JSONString: return IOTC_JSON_STRING;
    case JSONNumber: return IOTC_JSON_NUMBER;
    case JSONTrue: return IOTC_JSON_TRUE;
    case JSONFalse: return IOTC_JSON_FALSE;
    case JSONObject: return IOTC_JSON_OBJECT;
    case JSONArray: return IOTC_JSON_ARRAY;
    default: return IOTC_JSON_NULL;
    }
}

iotc_status_t iotc_json_parse(iotc_json_t *j, const char *buf, size_t len)
{
    size_t i = 0;
    if (buf == NULL || len == 0U) {
        return IOTC_E_FORMAT;
    }
    while (i < len && (buf[i] == ' ' || buf[i] == '\t' || buf[i] == '\r' || buf[i] == '\n')) {
        i++;
    }
    if (i == len || buf[i] != '{' || JSON_Validate(buf, len) != JSONSuccess) {
        return IOTC_E_FORMAT;
    }
    j->buf = buf;
    j->len = len;
    return IOTC_OK;
}

static iotc_status_t find(const iotc_json_t *j, const char *path, const char **value,
                          size_t *value_len, JSONTypes_t *type)
{
    switch (JSON_SearchConst(j->buf, j->len, path, strlen(path), value, value_len, type)) {
    case JSONSuccess: return IOTC_OK;
    case JSONNotFound: return IOTC_E_NOT_FOUND;
    default: return IOTC_E_ARG;   /* a path coreJSON can't use */
    }
}

iotc_status_t iotc_json_get_str(const iotc_json_t *j, const char *path,
                                const char **value, size_t *len)
{
    JSONTypes_t type;
    iotc_status_t s = find(j, path, value, len, &type);
    if (s == IOTC_OK && type != JSONString) {
        s = IOTC_E_FORMAT;
    }
    return s;
}

iotc_status_t iotc_json_get_u32(const iotc_json_t *j, const char *path, uint32_t *value)
{
    const char *v;
    size_t n;
    JSONTypes_t type;
    uint32_t out = 0;
    iotc_status_t s = find(j, path, &v, &n, &type);
    if (s != IOTC_OK) {
        return s;
    }
    if (type != JSONNumber || n == 0U) {
        return IOTC_E_FORMAT;
    }
    /* Digits only: no sign, fraction or exponent. JSON allows no leading
     * zeros, and coreJSON has checked that. */
    for (size_t i = 0; i < n; i++) {
        uint32_t d = (uint32_t)(unsigned char)v[i] - (uint32_t)'0';
        if (d > 9U || out > (UINT32_MAX - d) / 10U) {
            return IOTC_E_FORMAT;
        }
        out = out * 10U + d;
    }
    *value = out;
    return IOTC_OK;
}

iotc_status_t iotc_json_get_bool(const iotc_json_t *j, const char *path, bool *value)
{
    const char *v;
    size_t n;
    JSONTypes_t type;
    iotc_status_t s = find(j, path, &v, &n, &type);
    if (s != IOTC_OK) {
        return s;
    }
    if (type != JSONTrue && type != JSONFalse) {
        return IOTC_E_FORMAT;
    }
    *value = type == JSONTrue;
    return IOTC_OK;
}

static iotc_status_t get_of(const iotc_json_t *j, const char *path, JSONTypes_t want, iotc_json_t *out)
{
    const char *v;
    size_t n;
    JSONTypes_t type;
    iotc_status_t s = find(j, path, &v, &n, &type);
    if (s != IOTC_OK) {
        return s;
    }
    if (type != want) {
        return IOTC_E_FORMAT;
    }
    out->buf = v;
    out->len = n;
    return IOTC_OK;
}

iotc_status_t iotc_json_get_obj(const iotc_json_t *j, const char *path, iotc_json_t *out)
{
    return get_of(j, path, JSONObject, out);
}

iotc_status_t iotc_json_get_arr(const iotc_json_t *j, const char *path, iotc_json_t *out)
{
    return get_of(j, path, JSONArray, out);
}

iotc_status_t iotc_json_each(const iotc_json_t *j, iotc_json_member_fn fn, void *ctx)
{
    size_t start = 0, next = 0;
    JSONPair_t pair;
    for (;;) {
        JSONStatus_t r = JSON_Iterate(j->buf, j->len, &start, &next, &pair);
        if (r == JSONNotFound) {
            return IOTC_OK;
        }
        if (r != JSONSuccess || pair.key == NULL) {
            return IOTC_E_FORMAT;
        }
        iotc_json_t value = { pair.value, pair.valueLength };
        iotc_status_t s = fn(ctx, pair.key, pair.keyLength, &value, type_of(pair.jsonType));
        if (s != IOTC_OK) {
            return s;
        }
    }
}

iotc_status_t iotc_json_items(const iotc_json_t *arr, iotc_json_item_fn fn, void *ctx)
{
    size_t start = 0, next = 0;
    size_t index = 0;
    JSONPair_t pair;

    if (arr->len == 0U || arr->buf[0] != '[') {
        return IOTC_E_FORMAT;
    }
    for (;;) {
        JSONStatus_t r = JSON_Iterate(arr->buf, arr->len, &start, &next, &pair);
        if (r == JSONNotFound) {
            return IOTC_OK;
        }
        if (r != JSONSuccess || pair.key != NULL) {
            return IOTC_E_FORMAT;
        }
        iotc_json_t value = { pair.value, pair.valueLength };
        iotc_status_t s = fn(ctx, index++, &value, type_of(pair.jsonType));
        if (s != IOTC_OK) {
            return s;
        }
    }
}
