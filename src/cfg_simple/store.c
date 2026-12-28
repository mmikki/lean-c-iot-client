/*
 * Configuration kept across a restart (CFG-6; api-design.md, section 19).
 * Each domain applied is kept through the PAL as its message, as it came,
 * behind a header:
 *
 *     magic "IOTC", format 1, 3 bytes reserved (0), the message's length
 *     and its CRC-32 (IEEE), each 32 bits little-endian; then the message.
 *
 * iotc_cfg_simple_init() reads each domain's record into the client's MQTT
 * buffer, unused before the first connection, and takes it as a received
 * domain: parsed, checked, applied. A record that fails is erased, and
 * its domain stays on its defaults, at version 0, until the cloud sends it.
 */
#include <string.h>

#include "cfg_simple_private.h"

#define HEADER 16U

static uint32_t crc32(const uint8_t *b, size_t n)
{
    uint32_t crc = 0xFFFFFFFFU;

    for (size_t i = 0; i < n; i++) {
        crc ^= b[i];
        for (int k = 0; k < 8; k++) {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
    }
    return ~crc;
}

static void put32(uint8_t *b, uint32_t v)
{
    for (size_t i = 0; i < 4U; i++) {
        b[i] = (uint8_t)(v >> (8U * i));
    }
}

static uint32_t get32(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static const char *name_of(iotc_cfg_simple_t *r, size_t i, bool *kept)
{
    void *ctx;
    const iotc_cfg_domain_t *d = cfg_simple_domain(r, i, &ctx);

    *kept = !d->not_kept;
    return d->name;
}

void cfg_simple_keep(iotc_cfg_simple_t *r, size_t i, const uint8_t *msg, size_t len)
{
    uint8_t header[HEADER] = { 'I', 'O', 'T', 'C', 1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U };
    iotc_blob_t parts[2];
    bool kept;
    const char *name = name_of(r, i, &kept);
    iotc_status_t status;

    r->kept[i] = false;
    if (!kept) {
        return;
    }
    put32(&header[8], (uint32_t)len);
    put32(&header[12], crc32(msg, len));
    parts[0].data = header;
    parts[0].len = sizeof(header);
    parts[1].data = msg;
    parts[1].len = len;
    status = pal_store_write(iotc_module_pal(r->c), name, parts, 2);
    if (status == IOTC_OK) {
        r->kept[i] = true;
    } else if (status != IOTC_E_NOT_FOUND && IOTC_LOG_ON(IOTC_LOG_WARN)) {   /* NOT_FOUND: no storage */
        const iotc_log_field_t f[2] = {
            IOTC_F_STR(IOTC_KEY_DOMAIN, name),
            IOTC_F_I32(IOTC_KEY_ERROR, (int32_t)status),
        };

        iotc_log(r->c, IOTC_LOG_WARN, IOTC_LOG_CFG_STORE_FAILED, f, 2);
    }
}

static void restored(iotc_cfg_simple_t *r, const char *name, const cfg_simple_taken_t *t, int why)
{
    bool refused = t == NULL || t->result == IOTC_CFG_REFUSED;

    if (IOTC_LOG_ON(IOTC_LOG_INFO)) {
        const iotc_log_field_t f[3] = {
            IOTC_F_STR(IOTC_KEY_DOMAIN, name),
            IOTC_F_NAME(IOTC_KEY_CFG_RESULT, (uint32_t)(refused ? IOTC_CFG_REFUSED : t->result)),
            IOTC_F_NAME(IOTC_KEY_WHY, (uint32_t)why),
        };

        iotc_log(r->c, refused ? IOTC_LOG_WARN : IOTC_LOG_INFO, IOTC_LOG_CFG_RESTORED, f, why < 0 ? 2U : 3U);
    }
    if (t != NULL && r->cfg.on_event != NULL) {
        iotc_cfg_event_t e;

        memset(&e, 0, sizeof(e));
        e.domain = name;
        e.version = t->version;
        e.result = t->result;
        e.reason = t->reason;
        e.restored = true;
        r->cfg.on_event(r->cfg.event_ctx, &e);
    }
}

/* Domain i's record, if the PAL kept one. */
static void restore(iotc_cfg_simple_t *r, size_t i, uint8_t *buf, size_t cap)
{
    iotc_pal_t *p = iotc_module_pal(r->c);
    bool kept;
    const char *name = name_of(r, i, &kept);
    size_t len = 0;
    cfg_simple_taken_t t;
    iotc_status_t status;
    int why = (int)IOTC_REG_WHY_INVALID;

    if (!kept) {
        return;
    }
    status = pal_store_read(p, name, buf, cap, &len);
    if (status == IOTC_E_NOT_FOUND) {
        return;
    }
    if (status == IOTC_E_TOO_LARGE) {
        why = (int)IOTC_REG_WHY_TOO_LARGE;
    } else if (status != IOTC_OK || len < HEADER || memcmp(buf, "IOTC\x01\0\0\0", 8U) != 0 ||
               get32(&buf[8]) != len - HEADER) {
        /* not a record of this format */
    } else if (get32(&buf[12]) != crc32(&buf[HEADER], len - HEADER)) {
        why = (int)IOTC_REG_WHY_CRC;   /* a write cut short */
    } else if (cfg_simple_take(r, name, &buf[HEADER], len - HEADER, &t) == IOTC_OK) {
        if (t.result != IOTC_CFG_REFUSED) {
            memcpy(r->version[i], t.version, strlen(t.version) + 1U);   /* for the registration (CFG-4) */
            r->kept[i] = true;
            restored(r, name, &t, -1);
            return;
        }
        pal_store_erase(p, name);   /* the handler's check, after a firmware update */
        restored(r, name, &t, -1);
        return;
    }
    pal_store_erase(p, name);
    restored(r, name, NULL, why);
}

void cfg_simple_restore(iotc_cfg_simple_t *r)
{
    size_t cap = 0;
    uint8_t *buf = iotc_module_scratch(r->c, &cap);

    if (buf == NULL) {
        return;
    }
    for (size_t i = 0; i < CFG_SIMPLE_OWN_DOMAINS + r->cfg.n_domains; i++) {
        restore(r, i, buf, cap);
    }
    memset(buf, 0, cap);
}
