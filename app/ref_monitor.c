/* The reference applications' system monitor: ref_monitor.h. */
#include "ref_monitor.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "iotc/iotc_json.h"

/* --- Asking ----------------------------------------------------------------------- */

static uint32_t plus(uint32_t a, uint32_t b)
{
    return a > UINT32_MAX - b ? UINT32_MAX : a + b;
}

void ref_check_start(ref_check_state_t *c, uint32_t every_s, uint32_t now_s)
{
    memset(c, 0, sizeof(*c));
    c->every_s = every_s;
    ref_check_heard(c, now_s, 0U);
}

void ref_check_heard(ref_check_state_t *c, uint32_t now_s, uint32_t random)
{
    c->heard_s = now_s;
    c->id[0] = '\0';
    /* Up to a quarter sooner, so that a fleet's checks spread out. */
    c->ask_s = plus(now_s, c->every_s - random % (c->every_s / 4U + 1U));
    c->reconnect_s = plus(now_s, plus(c->every_s, c->every_s));
}

ref_check_t ref_check_look(ref_check_state_t *c, uint32_t now_s, bool connected, bool open, uint32_t random)
{
    if (c->every_s == 0U || !connected) {
        return REF_CHECK_NOTHING;   /* the client is connecting already */
    }
    if (now_s >= c->reconnect_s) {
        c->reconnect_s = plus(now_s, plus(c->every_s, c->every_s));
        return REF_CHECK_RECONNECT;
    }
    if (!open || now_s < c->ask_s) {
        return REF_CHECK_NOTHING;
    }
    (void)snprintf(c->id, sizeof(c->id), "%08" PRIx32, random);
    c->ask_s = plus(now_s, c->every_s / 12U + 1U);
    return REF_CHECK_ASK;
}

size_t ref_check_message(const ref_check_state_t *c, char *out, size_t cap)
{
    const int n = snprintf(out, cap, "{\"id\":\"%s\"}", c->id);

    return n > 0 && (size_t)n < cap ? (size_t)n : 0U;
}

bool ref_check_answer(ref_check_state_t *c, const uint8_t *msg, size_t len, bool retained)
{
    iotc_json_t j;
    const char *id;
    size_t id_len;

    if (retained || c->id[0] == '\0' || iotc_json_parse(&j, (const char *)msg, len) != IOTC_OK ||
        iotc_json_get_str(&j, "id", &id, &id_len) != IOTC_OK || id_len != REF_CHECK_ID_LEN ||
        memcmp(id, c->id, id_len) != 0) {
        return false;
    }
    c->id[0] = '\0';
    return true;
}

bool ref_check_refusal(uint8_t code)
{
    switch (code) {
    case 0x85:   /* client identifier not valid */
    case 0x86:   /* bad user name or password */
    case 0x87:   /* not authorized */
    case 0x8A:   /* banned */
    case 0x8C:   /* bad authentication method */
        return true;
    default:
        return false;
    }
}

/* --- Judging ---------------------------------------------------------------------- */

bool ref_monitor_conf_ok(const ref_monitor_conf_t *conf)
{
    return conf->service_s != 0U && conf->service_s < conf->restart_s && conf->restart_s <= conf->longest_s;
}

size_t ref_monitor_write(const ref_monitor_rec_t *r, char *text, size_t cap)
{
    const int n = snprintf(text, cap, "%" PRIu32 " %" PRIu32 "\n", r->restarts, r->silent_s);

    return n > 0 && (size_t)n < cap ? (size_t)n : 0U;
}

/* Digits up to `end`, which is taken too. */
static bool digits(const char **at, const char *stop, char end, uint32_t *value)
{
    uint64_t v = 0;
    const char *p = *at;

    while (p < stop && *p >= '0' && *p <= '9' && v <= UINT32_MAX) {
        v = v * 10U + (uint64_t)(*p - '0');
        p++;
    }
    if (p == *at || p >= stop || *p != end || v > UINT32_MAX) {
        return false;
    }
    *value = (uint32_t)v;
    *at = p + 1;
    return true;
}

bool ref_monitor_read(ref_monitor_rec_t *r, const char *text, size_t len)
{
    const char *at = text;
    const char *const stop = text + len;
    ref_monitor_rec_t got = { 0, 0 };

    memset(r, 0, sizeof(*r));
    if (!digits(&at, stop, ' ', &got.restarts) || !digits(&at, stop, '\n', &got.silent_s) || at != stop) {
        return false;
    }
    *r = got;
    return true;
}

ref_monitor_step_t ref_monitor_step(const ref_monitor_conf_t *conf, const ref_monitor_now_t *now)
{
    uint32_t wait = conf->longest_s;

    if (now->rec != NULL) {
        wait = conf->restart_s;
        for (uint32_t i = 0; i < now->rec->restarts && wait < conf->longest_s; i++) {
            wait = plus(wait, wait);
        }
        wait = wait < conf->longest_s ? wait : conf->longest_s;
    }
    /* An update's limits are far shorter than the longest wait. One that is still
     * under way then isn't. */
    if (now->updating && now->silent_s < conf->longest_s) {
        return REF_MONITOR_NOTHING;
    }
    wait = plus(wait, conf->spread_s != 0U ? now->random % conf->spread_s : 0U);
    if (now->put_off) {
        wait = plus(wait, conf->hold_s);
    }
    if (now->silent_s >= wait) {
        return REF_MONITOR_RESTART;
    }
    return now->silent_s >= conf->service_s ? REF_MONITOR_SERVICE : REF_MONITOR_NOTHING;
}

void ref_monitor_count(ref_monitor_rec_t *r, uint32_t silent_s)
{
    r->restarts = plus(r->restarts, 1U);
    r->silent_s = plus(r->silent_s, silent_s);
}
