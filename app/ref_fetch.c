/* A file read over MQTT, piece by piece: ref_fetch.h. */
#include "ref_fetch.h"

#include <stdio.h>
#include <string.h>

static bool past(uint32_t now, uint32_t at)
{
    return (int32_t)(now - at) >= 0;
}

static void sooner(uint32_t *next, uint32_t at)
{
    if ((int32_t)(at - *next) < 0) {
        *next = at;
    }
}

static void ask_now(ref_fetch_t *f, uint32_t now)
{
    f->waiting = false;
    f->next_ms = now;
    f->wait_ms = REF_FETCH_ASK_MS;
}

bool ref_fetch_version_ok(const char *version)
{
    static const uint32_t most[] = { 255U, 255U, 65535U };

    for (size_t part = 0; part < 3U; part++) {
        const char *const first = version;
        uint32_t n = 0;

        while (*version >= '0' && *version <= '9' && n <= most[part]) {
            n = n * 10U + (uint32_t)(*version - '0');
            version++;
        }
        if (version == first || n > most[part] || (*first == '0' && version != first + 1) ||
            *version != (part < 2U ? '.' : '\0')) {
            return false;
        }
        version++;
    }
    return true;
}

void ref_fetch_start(ref_fetch_t *f, const char *topic, const char *version, char place, uint32_t piece,
                     uint32_t room, uint32_t now)
{
    memset(f, 0, sizeof(*f));
    f->topic = topic;
    (void)snprintf(f->version, sizeof(f->version), "%s", version);
    f->place = place;
    f->piece = piece;
    f->room = room;
    f->start_ms = now;
    f->limit_ms = REF_FETCH_LIMIT_MS;
    f->active = true;
    ask_now(f, now);
}

ref_fetch_do_t ref_fetch_look(ref_fetch_t *f, uint32_t now, bool may_ask, uint32_t *next)
{
    if (!f->active) {
        return REF_FETCH_NOTHING;
    }
    if (past(now, f->start_ms + f->limit_ms)) {
        f->active = false;
        return REF_FETCH_GIVE_UP;
    }
    sooner(next, f->start_ms + f->limit_ms);
    if (!may_ask) {
        ask_now(f, now);   /* an answer to the last question may be lost with its connection */
        return REF_FETCH_NOTHING;
    }
    if (!past(now, f->next_ms)) {
        sooner(next, f->next_ms);
        return REF_FETCH_NOTHING;
    }
    f->waiting = true;
    f->asked_ms = now;
    f->next_ms = now + f->wait_ms;
    f->wait_ms = f->wait_ms > REF_FETCH_ASK_MAX_MS / 2U ? REF_FETCH_ASK_MAX_MS : f->wait_ms * 2U;
    sooner(next, f->next_ms);
    return REF_FETCH_ASK;
}

size_t ref_fetch_message(const ref_fetch_t *f, char *out, size_t cap)
{
    int n = snprintf(out, cap, "{\"version\":\"%s\",\"place\":\"%c\",\"at\":%u,\"len\":%u}", f->version, f->place,
                     (unsigned int)f->at, (unsigned int)f->piece);

    return n > 0 && (size_t)n < cap ? (size_t)n : 0U;
}

ref_piece_t ref_fetch_answer(const ref_fetch_t *f, const uint8_t *topic, size_t topic_len, size_t len)
{
    char expected[REF_FETCH_TOPIC_MAX];
    int n;

    if (!f->active || !f->waiting || len > f->piece) {
        return REF_PIECE_DROPPED;
    }
    n = snprintf(expected, sizeof(expected), "%s/%s/%c/%u", f->topic, f->version, f->place, (unsigned int)f->at);
    if (n <= 0 || (size_t)n >= sizeof(expected) || (size_t)n != topic_len || memcmp(topic, expected, topic_len) != 0) {
        return REF_PIECE_DROPPED;
    }
    if (len == 0U && f->at == 0U) {
        return REF_PIECE_NO_FILE;
    }
    if (len > f->room - f->at) {
        return REF_PIECE_NO_ROOM;
    }
    return len < f->piece ? REF_PIECE_LAST : REF_PIECE_NEXT;
}

void ref_fetch_taken(ref_fetch_t *f, uint32_t len, uint32_t now)
{
    f->at += len;
    if (len < f->piece) {
        f->active = false;
    }
    ask_now(f, past(now, f->asked_ms + f->gap_ms) ? now : f->asked_ms + f->gap_ms);
}
