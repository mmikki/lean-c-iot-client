/*
 * The areas QEMU loads (area.h).
 */
#include "area.h"

#include <string.h>

bool area_open(area_t *a, const uint8_t *base, size_t size, const char magic[4])
{
    a->base = base;
    a->size = size;
    return size >= 8U && memcmp(base, magic, 4) == 0;
}

bool area_next(const area_t *a, size_t *at, uint16_t *tag, const uint8_t **value, size_t *len)
{
    uint16_t t;
    size_t n;

    if (*at + 4U > a->size) {
        return false;
    }
    t = (uint16_t)(a->base[*at] | (unsigned)a->base[*at + 1U] << 8);
    n = (size_t)(a->base[*at + 2U] | (unsigned)a->base[*at + 3U] << 8);
    if (t == 0U || *at + 4U + n > a->size) {
        return false;
    }
    *tag = t;
    *value = a->base + *at + 4U;
    *len = n;
    *at += 4U + n;
    return true;
}

bool area_get(const area_t *a, uint16_t tag, const uint8_t **value, size_t *len)
{
    size_t at = 4;
    uint16_t t;

    while (area_next(a, &at, &t, value, len)) {
        if (t == tag) {
            return true;
        }
    }
    return false;
}

uint32_t area_u32(const area_t *a, uint16_t tag, uint32_t dflt)
{
    const uint8_t *v;
    size_t len;

    if (!area_get(a, tag, &v, &len) || len != 4U) {
        return dflt;
    }
    return (uint32_t)v[0] | (uint32_t)v[1] << 8 | (uint32_t)v[2] << 16 | (uint32_t)v[3] << 24;
}

bool area_str(const area_t *a, uint16_t tag, char *out, size_t size)
{
    const uint8_t *v;
    size_t len;

    if (!area_get(a, tag, &v, &len) || len >= size) {
        return false;
    }
    memcpy(out, v, len);
    out[len] = '\0';
    return true;
}
