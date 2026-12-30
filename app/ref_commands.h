/*
 * The reference applications' commands (app/iotc_ref.c and
 * app/freertos/iotc_ref_fw.c): what a command on c2d/{serial}/cmd asks,
 * and the reply for d2c/{serial}/reply.
 *
 * A command is a JSON object: "do", the command's name, and "id", a name or a
 * number, which every command needs: the reply carries it back so the cloud can
 * match it, and it is how a command that comes twice is known.
 * - {"do":"ping","id":7} is answered {"do":"ping","id":7,"uptime_s":N}:
 *   the device is there, how long a round trip takes, and, by uptime_s,
 *   whether it restarted;
 * - {"do":"led","id":8,"on":true} switches the LED, and is answered
 *   {"do":"led","id":8,"on":true} once it is set, or with
 *   "error":"failed" if it can't be. A device without one doesn't know the
 *   command, and one without a true or false "on" is malformed;
 * - the same command again, with its ID, isn't done again: it gets the
 *   first one's reply. Another command with that ID is answered
 *   "error":"id_used", and not done;
 * - one too many is answered "error":"too_often", and not done;
 * - a command it doesn't know is answered {"do":...,"id":...,
 *   "error":"unknown"}, and one it can't read {"error":"malformed"}: a
 *   device says no, rather than echo what it was sent.
 * Names and string IDs are 1 to REF_NAME_MAX characters of
 * [A-Za-z0-9._:-], so a reply never repeats what it can't vouch for.
 *
 * What a product copies from here (docs/command-guide.md, section 3):
 * - An ID is against repeats, a limit against whoever sends a new one each time.
 * - Only commands that change something are remembered. A ping is a question,
 *   answered anew, and a flood of them doesn't push out what must be known.
 * - Off is the LED's safe state, so it is always obeyed: no ID, limit or
 *   full memory stands in its way.
 * - Replies have a limit of their own, as they share the client's publish
 *   limit (MQTT-12) with the telemetry. A refusal is a reply too: in a flood only
 *   the first is answered.
 * - And only so many replies wait for the server's acknowledgement at once. They share
 *   the client's places for that (IOTC_QOS1_SLOTS) with the telemetry, and on a slow link a limit in
 *   time alone would let them take every one.
 * - The memory is in RAM. A command that would do harm if it were done again
 *   after a restart needs its ID in storage, before it is done.
 *
 * A command is part of the device's work, and never reaches a device the
 * cloud holds. What is done to the device itself, such as a software
 * update, is maintenance (c2d/{serial}/maint), not a command
 * (docs/cloud-guide.md, section 7; docs/maintenance-guide.md).
 */
#ifndef REF_COMMANDS_H
#define REF_COMMANDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ref_io.h"
#include "ref_limit.h"

#define REF_NAME_MAX 32U
/* The longest reply: an unknown command with a name and an ID of
 * REF_NAME_MAX characters each. */
#define REF_REPLY_MAX 128U

typedef enum {
    REF_CMD_PING,
    REF_CMD_LED,
    REF_CMD_UNKNOWN,
    REF_CMD_MALFORMED,
    REF_CMD_AGAIN,          /* done before: the same reply */
    REF_CMD_ID_USED,        /* by another command */
    REF_CMD_TOO_OFTEN,
    REF_CMD_RETAINED        /* for whoever subscribes later: never done, no reply */
} ref_cmd_t;

/* Replies, and times the LED is switched on. A real output's limit is what its part is made
 * for. */
#define REF_REPLIES { 6U, 1U }
#define REF_SWITCHES { 10U, 6U }

/* Replies that wait for the server's acknowledgement, at most: half of the client's
 * places, IOTC_QOS1_SLOTS, by default. The rest is the telemetry's and the events'. */
#define REF_REPLIES_WAITING 2U

/* At least as many as the cloud can have waiting for a reply at once. */
#define REF_DONE_MAX 4U

/* 7 and "7" are two IDs. */
typedef struct {
    char name[REF_NAME_MAX + 1U];
    bool is_number;
    uint32_t number;
} ref_id_t;

typedef struct {
    ref_id_t id;                  /* no name and no number: free */
    uint32_t content;             /* a hash of the command as it came */
    size_t reply_len;
    char reply[REF_REPLY_MAX];
} ref_done_t;

/* What the device remembers of its commands. The client's task only. */
typedef struct {
    ref_done_t done[REF_DONE_MAX];
    uint32_t next;                /* the oldest, which goes first */
    ref_limit_t replies;
    ref_limit_t switches;
    bool told;                    /* a refusal, since the last reply */
    unsigned int waiting;         /* replies sent and not yet acknowledged: the application sets it before
                                   * each ref_command() */
} ref_commands_t;

void ref_commands_start(ref_commands_t *g, uint32_t uptime_s);

/* Do the command in cmd, with the device's io, or NULL for none. Its reply
 * is in out, *out_len bytes; *out_len is 0 if there is none: for a retained
 * command, for want of replies left, while REF_REPLIES_WAITING of them wait, or if it
 * doesn't fit cap, which REF_REPLY_MAX always does. */
ref_cmd_t ref_command(ref_commands_t *g, const uint8_t *cmd, size_t len, bool retained, uint32_t uptime_s,
                      const ref_io_t *io, char *out, size_t cap, size_t *out_len);

/* 1 to REF_NAME_MAX characters of [A-Za-z0-9._:-]: none that JSON escapes. */
bool ref_name_ok(const char *s, size_t len);

/* Seconds since the start, from the PAL's 32-bit millisecond clock,
 * which wraps after 49 days: counted on, so the application calls
 * ref_uptime_s() at least every 24 days, as its main loop does. A now_ms a
 * little older than the last call's changes nothing. */
typedef struct {
    uint32_t s;
    uint32_t rem_ms;
    uint32_t last_ms;
} ref_uptime_t;

void ref_uptime_start(ref_uptime_t *u, uint32_t now_ms);
uint32_t ref_uptime_s(ref_uptime_t *u, uint32_t now_ms);

/* Something done every so often. Start with { now, 0 }: due at once. */
typedef struct {
    uint32_t at;        /* the next time */
    uint32_t every_ms;  /* the interval it counts, from the last time; 0: none */
} ref_timer_t;

/* A new interval counts from the last time too: a shorter one doesn't wait
 * for the old one, and changing it often doesn't make more of them.
 * every_ms: at most a day; 0, off, changes nothing. */
void ref_every(ref_timer_t *t, uint32_t every_ms);
/* Whether it is time now, and then t->at is the next time. While it is off,
 * a time that has passed keeps up with the clock, so that it is due at once
 * when it is on again: one 24.9 days old, half the 32-bit clock, would look
 * like one ahead. */
bool ref_due(ref_timer_t *t, uint32_t now_ms, uint32_t every_ms, bool on);

/* The command's name in the log: "ping", "led", "unknown", "malformed", "again",
 * "id_used", "too_often" or "retained". */
const char *ref_command_name(ref_cmd_t c);

#endif /* REF_COMMANDS_H */
