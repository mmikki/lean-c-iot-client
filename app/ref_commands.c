/*
 * The reference applications' commands: ref_commands.h. Read with the
 * client's JSON reader, which the fuzz targets exercise, and written with
 * its writer; no allocation.
 */
#include "ref_commands.h"

#include <string.h>

#include "iotc/iotc_json.h"

bool ref_name_ok(const char *s, size_t len)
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
    bool on;            /* the LED's */
} command_t;

/* do and id: false if they can't be read. */
static bool read_names(const iotc_json_t *j, command_t *c)
{
    iotc_status_t s;

    if (iotc_json_get_str(j, "do", &c->name, &c->name_len) != IOTC_OK || !ref_name_ok(c->name, c->name_len)) {
        return false;
    }
    s = iotc_json_get_str(j, "id", &c->id, &c->id_len);
    if (s == IOTC_OK) {
        c->has_id = true;
        return ref_name_ok(c->id, c->id_len);
    }
    if (s == IOTC_E_FORMAT && iotc_json_get_u32(j, "id", &c->id_number) == IOTC_OK) {
        c->has_id = true;
        c->id_is_number = true;
        return true;
    }
    return s == IOTC_E_NOT_FOUND;
}

static bool is(const command_t *c, const char *name)
{
    return c->name_len == strlen(name) && memcmp(c->name, name, c->name_len) == 0;
}

static ref_cmd_t read_command(const uint8_t *cmd, size_t len, const ref_io_t *io, command_t *c)
{
    iotc_json_t j;

    memset(c, 0, sizeof(*c));
    if (iotc_json_parse(&j, (const char *)cmd, len) != IOTC_OK || !read_names(&j, c)) {
        return REF_CMD_MALFORMED;
    }
    if (is(c, "ping")) {
        return REF_CMD_PING;
    }
    if (is(c, "led") && io != NULL && io->led != NULL) {
        return iotc_json_get_bool(&j, "on", &c->on) == IOTC_OK ? REF_CMD_LED : REF_CMD_MALFORMED;
    }
    return REF_CMD_UNKNOWN;
}

ref_cmd_t ref_command(const uint8_t *cmd, size_t len, uint32_t uptime_s, const ref_io_t *io, char *out,
                      size_t cap, size_t *out_len)
{
    iotc_json_writer_t w;
    command_t c;
    ref_cmd_t kind;

    *out_len = 0;
    iotc_json_begin(&w, out, cap);
    kind = read_command(cmd, len, io, &c);
    if (kind == REF_CMD_MALFORMED) {
        iotc_json_str(&w, "error", "malformed");
    } else {
        iotc_json_strn(&w, "do", c.name, c.name_len);
        if (c.has_id && c.id_is_number) {
            iotc_json_u32(&w, "id", c.id_number);
        } else if (c.has_id) {
            iotc_json_strn(&w, "id", c.id, c.id_len);
        }
        if (kind == REF_CMD_PING) {
            iotc_json_u32(&w, "uptime_s", uptime_s);
        } else if (kind == REF_CMD_LED) {
            if (io->led(io->ctx, c.on)) {
                iotc_json_bool(&w, "on", c.on);
            } else {
                iotc_json_str(&w, "error", "failed");
            }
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
    case REF_CMD_LED:
        return "led";
    case REF_CMD_UNKNOWN:
        return "unknown";
    case REF_CMD_MALFORMED:
        break;
    }
    return "malformed";
}

void ref_every(ref_timer_t *t, uint32_t every_ms)
{
    if (every_ms != 0U && t->every_ms != 0U) {
        t->at += every_ms - t->every_ms;
        t->every_ms = every_ms;
    }
}

bool ref_due(ref_timer_t *t, uint32_t now_ms, uint32_t every_ms, bool on)
{
    ref_every(t, every_ms);
    if ((int32_t)(now_ms - t->at) < 0) {
        return false;
    }
    t->at = on ? now_ms + every_ms : now_ms;
    t->every_ms = on ? every_ms : 0U;
    return on;
}

void ref_uptime_start(ref_uptime_t *u, uint32_t now_ms)
{
    memset(u, 0, sizeof(*u));
    u->last_ms = now_ms;
}

uint32_t ref_uptime_s(ref_uptime_t *u, uint32_t now_ms)
{
    uint32_t elapsed = now_ms - u->last_ms;   /* across a wrap too */

    if (elapsed > (uint32_t)INT32_MAX) {
        return u->s;   /* a time read before the last call's: not 49 days later */
    }
    u->last_ms = now_ms;
    u->s += elapsed / 1000U;
    u->rem_ms += elapsed % 1000U;
    u->s += u->rem_ms / 1000U;
    u->rem_ms %= 1000U;
    return u->s;
}
