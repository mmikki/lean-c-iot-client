/*
 * The reference applications' commands: ref_commands.h. Read with the
 * client's JSON reader, which the fuzz targets exercise, and written with
 * its writer; no allocation.
 */
#include "ref_commands.h"

#include <stdbool.h>
#include <string.h>

#include "iotc/iotc_json.h"

/* 1 to REF_NAME_MAX characters of [A-Za-z0-9._:-]: none that JSON escapes. */
static bool name_ok(const char *s, size_t len)
{
    if (len == 0U || len > REF_NAME_MAX) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char ch = s[i];
        bool ok = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                  ch == '.' || ch == '_' || ch == ':' || ch == '-';

        if (!ok) {
            return false;
        }
    }
    return true;
}

typedef struct {
    const char *name;
    size_t name_len;
    bool has_id;
    bool id_is_number;
    const char *id;
    size_t id_len;
    uint32_t id_number;
} command_t;

static bool read_command(const uint8_t *cmd, size_t len, command_t *c)
{
    iotc_json_t j;
    iotc_status_t s;

    memset(c, 0, sizeof(*c));
    if (iotc_json_parse(&j, (const char *)cmd, len) != IOTC_OK ||
        iotc_json_get_str(&j, "do", &c->name, &c->name_len) != IOTC_OK || !name_ok(c->name, c->name_len)) {
        return false;
    }
    s = iotc_json_get_str(&j, "id", &c->id, &c->id_len);
    if (s == IOTC_OK) {
        c->has_id = true;
        return name_ok(c->id, c->id_len);
    }
    if (s == IOTC_E_FORMAT && iotc_json_get_u32(&j, "id", &c->id_number) == IOTC_OK) {
        c->has_id = true;
        c->id_is_number = true;
        return true;
    }
    return s == IOTC_E_NOT_FOUND;
}

ref_cmd_t ref_command(const uint8_t *cmd, size_t len, uint32_t uptime_s, char *out, size_t cap,
                      size_t *out_len)
{
    iotc_json_writer_t w;
    command_t c;
    ref_cmd_t kind;

    *out_len = 0;
    iotc_json_begin(&w, out, cap);
    if (!read_command(cmd, len, &c)) {
        kind = REF_CMD_MALFORMED;
        iotc_json_str(&w, "error", "malformed");
    } else {
        kind = c.name_len == 4U && memcmp(c.name, "ping", 4U) == 0 ? REF_CMD_PING : REF_CMD_UNKNOWN;
        iotc_json_strn(&w, "do", c.name, c.name_len);
        if (c.has_id && c.id_is_number) {
            iotc_json_u32(&w, "id", c.id_number);
        } else if (c.has_id) {
            iotc_json_strn(&w, "id", c.id, c.id_len);
        }
        if (kind == REF_CMD_PING) {
            iotc_json_u32(&w, "uptime_s", uptime_s);
        } else {
            iotc_json_str(&w, "error", "unknown");
        }
    }
    if (iotc_json_finish(&w, out_len) != IOTC_OK) {
        *out_len = 0;
    }
    return kind;
}

const char *ref_command_name(ref_cmd_t c)
{
    switch (c) {
    case REF_CMD_PING:
        return "ping";
    case REF_CMD_UNKNOWN:
        return "unknown";
    case REF_CMD_MALFORMED:
        break;
    }
    return "malformed";
}

void ref_uptime_start(ref_uptime_t *u, uint32_t now_ms)
{
    memset(u, 0, sizeof(*u));
    u->last_ms = now_ms;
}

uint32_t ref_uptime_s(ref_uptime_t *u, uint32_t now_ms)
{
    uint32_t elapsed = now_ms - u->last_ms;   /* across a wrap too */

    u->last_ms = now_ms;
    u->s += elapsed / 1000U;
    u->rem_ms += elapsed % 1000U;
    u->s += u->rem_ms / 1000U;
    u->rem_ms %= 1000U;
    return u->s;
}
