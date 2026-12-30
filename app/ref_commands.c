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
    ref_id_t id;
    bool on;            /* the LED's */
} command_t;

/* do and id: false if they can't be read. */
static bool read_names(const iotc_json_t *j, command_t *c)
{
    const char *id;
    size_t id_len;

    if (iotc_json_get_str(j, "do", &c->name, &c->name_len) != IOTC_OK || !ref_name_ok(c->name, c->name_len)) {
        return false;
    }
    if (iotc_json_get_str(j, "id", &id, &id_len) == IOTC_OK) {
        if (!ref_name_ok(id, id_len)) {
            return false;
        }
        memcpy(c->id.name, id, id_len);   /* the rest is 0 */
        return true;
    }
    c->id.is_number = iotc_json_get_u32(j, "id", &c->id.number) == IOTC_OK;
    return c->id.is_number;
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

/* --- What was done ---------------------------------------------------------------- */

/* FNV-1a. It tells a repeat from a mistake, and protects nothing: whoever
 * makes two commands with the same hash and ID only gets the first one's reply. */
static uint32_t hash(const uint8_t *p, size_t len)
{
    uint32_t h = 2166136261U;

    for (size_t i = 0; i < len; i++) {
        h = (h ^ p[i]) * 16777619U;
    }
    return h;
}

static const ref_done_t *find(const ref_commands_t *g, const command_t *c)
{
    for (size_t i = 0; i < REF_DONE_MAX; i++) {
        const ref_id_t *id = &g->done[i].id;

        if (id->is_number == c->id.is_number && id->number == c->id.number && strcmp(id->name, c->id.name) == 0) {
            return &g->done[i];
        }
    }
    return NULL;
}

static void remember(ref_commands_t *g, const command_t *c, uint32_t content, const char *reply, size_t len)
{
    ref_done_t *d = &g->done[g->next];

    g->next = (g->next + 1U) % REF_DONE_MAX;
    d->id = c->id;
    d->content = content;
    d->reply_len = len;   /* 0 if it didn't fit: then the repeat has none either */
    memcpy(d->reply, reply, len);
}

/* --- A command ------------------------------------------------------------------------ */

void ref_commands_start(ref_commands_t *g, uint32_t uptime_s)
{
    memset(g, 0, sizeof(*g));
    g->replies.since_s = uptime_s;
    g->switches.since_s = uptime_s;
}

/* Whether to do it at all, before anything is done. */
static ref_cmd_t judge(ref_commands_t *g, ref_cmd_t kind, const command_t *c, uint32_t content, uint32_t uptime_s,
                       bool may_reply, const ref_done_t **before)
{
    static const ref_limit_rule_t switches = REF_SWITCHES;

    *before = NULL;
    if (kind == REF_CMD_MALFORMED || (kind == REF_CMD_LED && !c->on)) {
        return kind;   /* nothing to do, or the safe state: always */
    }
    if (!may_reply) {
        return REF_CMD_TOO_OFTEN;   /* also what could be done: nobody would hear of it */
    }
    if (kind == REF_CMD_LED) {
        *before = find(g, c);
        if (*before != NULL) {
            return (*before)->content == content ? REF_CMD_AGAIN : REF_CMD_ID_USED;
        }
        if (!ref_limit_take(&g->switches, &switches, uptime_s)) {
            return REF_CMD_TOO_OFTEN;
        }
    }
    return kind;
}

static const char *refusal(ref_cmd_t kind)
{
    switch (kind) {
    case REF_CMD_ID_USED:
        return "id_used";
    case REF_CMD_TOO_OFTEN:
        return "too_often";
    default:
        return "unknown";
    }
}

/* Do it, and write its reply: its length, or 0 if it doesn't fit. */
static size_t answer(ref_cmd_t kind, const command_t *c, uint32_t uptime_s, const ref_io_t *io, char *out, size_t cap)
{
    iotc_json_writer_t w;
    size_t len = 0;

    iotc_json_begin(&w, out, cap);
    if (kind == REF_CMD_MALFORMED) {
        iotc_json_str(&w, "error", "malformed");
    } else {
        iotc_json_strn(&w, "do", c->name, c->name_len);
        if (c->id.is_number) {
            iotc_json_u32(&w, "id", c->id.number);
        } else {
            iotc_json_str(&w, "id", c->id.name);
        }
        if (kind == REF_CMD_PING) {
            iotc_json_u32(&w, "uptime_s", uptime_s);
        } else if (kind != REF_CMD_LED) {
            iotc_json_str(&w, "error", refusal(kind));
        } else if (io->led(io->ctx, c->on)) {
            iotc_json_bool(&w, "on", c->on);
        } else {
            iotc_json_str(&w, "error", "failed");
        }
    }
    return iotc_json_finish(&w, &len) == IOTC_OK ? len : 0U;
}

ref_cmd_t ref_command(ref_commands_t *g, const uint8_t *cmd, size_t len, bool retained, uint32_t uptime_s,
                      const ref_io_t *io, char *out, size_t cap, size_t *out_len)
{
    static const ref_limit_rule_t replies = REF_REPLIES;
    const uint32_t content = hash(cmd, len);
    const bool room = g->waiting < REF_REPLIES_WAITING;
    const ref_done_t *before;
    command_t c;
    ref_cmd_t kind;
    bool may_reply;

    *out_len = 0;
    if (retained) {
        return REF_CMD_RETAINED;
    }
    cap = cap < REF_REPLY_MAX ? cap : REF_REPLY_MAX;   /* so that what is sent can be remembered */
    may_reply = room && ref_limit_take(&g->replies, &replies, uptime_s);
    kind = read_command(cmd, len, io, &c);
    kind = judge(g, kind, &c, content, uptime_s, may_reply, &before);
    if (kind == REF_CMD_AGAIN) {
        if (before->reply_len <= cap) {
            memcpy(out, before->reply, before->reply_len);
            *out_len = before->reply_len;
        }
    } else {
        *out_len = answer(kind, &c, uptime_s, io, out, cap);
    }
    if (kind == REF_CMD_LED && c.on) {
        remember(g, &c, content, out, *out_len);
    }
    if (may_reply) {
        g->told = false;
    } else if (room && kind == REF_CMD_TOO_OFTEN && !g->told) {
        g->told = true;   /* the first refusal for want of replies is still said */
    } else {
        *out_len = 0;
        kind = kind == REF_CMD_MALFORMED ? REF_CMD_TOO_OFTEN : kind;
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
    case REF_CMD_AGAIN:
        return "again";
    case REF_CMD_ID_USED:
        return "id_used";
    case REF_CMD_TOO_OFTEN:
        return "too_often";
    case REF_CMD_RETAINED:
        return "retained";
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
