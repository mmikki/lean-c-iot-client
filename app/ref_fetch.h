/*
 * A file read over MQTT, piece by piece (docs/api-design.md, 40.4): the
 * reference firmware's way to an update.
 *
 *   d2c/{serial}/fw/get               {"version":"1.3.0","place":"B","at":65536,"len":512}
 *   c2d/{serial}/fw/1.3.0/B/65536     the bytes, and nothing else
 *
 * 1. The device asks for one piece at a time, from where it has got to.
 * 2. The answer's topic says what it is. Any but the one waited for is dropped.
 * 3. No answer: it asks again, after 5 s, then twice as long each time, up to a minute.
 * 4. A piece shorter than asked for is the last. An empty one at the start: no such file.
 * 5. After an hour, or more bytes than there is room for, it has failed.
 *
 * Only the rules: no client, no flash, no clock. A product that reads its
 * image another way, such as by HTTP range requests, replaces this file.
 */
#ifndef REF_FETCH_H
#define REF_FETCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ref_commands.h"

#define REF_FETCH_ASK_MS 5000U
#define REF_FETCH_ASK_MAX_MS 60000U
#define REF_FETCH_LIMIT_MS 3600000U
#define REF_FETCH_MESSAGE_MAX 112U
#define REF_FETCH_TOPIC_MAX 128U

typedef struct {
    const char *topic;          /* "c2d/{serial}/fw": the caller keeps it */
    char version[REF_NAME_MAX + 1U];
    char place;
    uint32_t piece;             /* the most in one answer */
    uint32_t room;
    uint32_t at;                /* how far it has got */
    uint32_t gap_ms;            /* the least from one question to the next: 0, or set after the start */
    uint32_t limit_ms;          /* rule 5's hour, or set after the start */
    uint32_t start_ms;
    uint32_t asked_ms;
    uint32_t next_ms;           /* when to ask */
    uint32_t wait_ms;           /* how long the next wait for an answer is */
    bool active;
    bool waiting;               /* asked, and not answered */
} ref_fetch_t;

/* Three numbers, as an image's header has them: "255.255.65535" at most, and
 * written one way only, so "1.03.0" isn't one. */
bool ref_fetch_version_ok(const char *version);

void ref_fetch_start(ref_fetch_t *f, const char *topic, const char *version, char place, uint32_t piece,
                     uint32_t room, uint32_t now);

typedef enum {
    REF_FETCH_NOTHING,
    REF_FETCH_ASK,          /* publish ref_fetch_message() */
    REF_FETCH_GIVE_UP       /* too long: it is over */
} ref_fetch_do_t;

/* What to do now. may_ask: connected, subscribed, and the cloud has answered
 * the registration. Without that it waits, and then asks at once. *next: when
 * to look again, if that is sooner. */
ref_fetch_do_t ref_fetch_look(ref_fetch_t *f, uint32_t now, bool may_ask, uint32_t *next);

/* The question, NUL-terminated: its length, or 0 if it doesn't fit. */
size_t ref_fetch_message(const ref_fetch_t *f, char *out, size_t cap);

typedef enum {
    REF_PIECE_DROPPED,      /* not the one waited for */
    REF_PIECE_NEXT,         /* take it: these bytes belong at f->at */
    REF_PIECE_LAST,         /* the same, perhaps with none, and the file ends */
    REF_PIECE_NO_FILE,
    REF_PIECE_NO_ROOM
} ref_piece_t;

ref_piece_t ref_fetch_answer(const ref_fetch_t *f, const uint8_t *topic, size_t topic_len, size_t len);

/* The piece is where it belongs: go on after it. */
void ref_fetch_taken(ref_fetch_t *f, uint32_t len, uint32_t now);

#endif /* REF_FETCH_H */
