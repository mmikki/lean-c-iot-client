/*
 * The reference applications' commands (app/iotc_ref.c and
 * app/freertos/iotc_ref_fw.c): what a command on c2d/{serial}/cmd asks,
 * and the reply for d2c/{serial}/reply.
 *
 * A command is a JSON object: "do", the command's name, and "id", which
 * the reply carries back so the cloud can match it, a name or a number.
 * - {"do":"ping","id":7} is answered {"do":"ping","id":7,"uptime_s":N}:
 *   the device is there, how long a round trip takes, and, by uptime_s,
 *   whether it restarted;
 * - {"do":"led","id":8,"on":true} switches the LED, and is answered
 *   {"do":"led","id":8,"on":true} once it is set, or with
 *   "error":"failed" if it can't be. A device without one doesn't know the
 *   command, and one without a true or false "on" is malformed;
 * - a command it doesn't know is answered {"do":...,"id":...,
 *   "error":"unknown"}, and one it can't read {"error":"malformed"}: a
 *   device says no, rather than echo what it was sent.
 * Names and string IDs are 1 to REF_NAME_MAX characters of
 * [A-Za-z0-9._:-], so a reply never repeats what it can't vouch for.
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

#define REF_NAME_MAX 32U
/* The longest reply: an unknown command with a name and an ID of
 * REF_NAME_MAX characters each. */
#define REF_REPLY_MAX 128U

typedef enum {
    REF_CMD_PING,
    REF_CMD_LED,
    REF_CMD_UNKNOWN,
    REF_CMD_MALFORMED
} ref_cmd_t;

/* Do the command in cmd, with the device's io, or NULL for none. Its reply
 * is in out, *out_len bytes; *out_len is 0
 * if the reply doesn't fit cap, which REF_REPLY_MAX always does. */
ref_cmd_t ref_command(const uint8_t *cmd, size_t len, uint32_t uptime_s, const ref_io_t *io, char *out,
                      size_t cap, size_t *out_len);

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

/* The command's name in the log: "ping", "led", "unknown" or "malformed". */
const char *ref_command_name(ref_cmd_t c);

#endif /* REF_COMMANDS_H */
