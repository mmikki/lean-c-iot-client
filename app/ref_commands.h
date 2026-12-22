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
 * - a command it doesn't know is answered {"do":...,"id":...,
 *   "error":"unknown"}, and one it can't read {"error":"malformed"}: a
 *   device says no, rather than echo what it was sent.
 * Names and string IDs are 1 to REF_NAME_MAX characters of
 * [A-Za-z0-9._:-], so a reply never repeats what it can't vouch for.
 * Commands that change the device, such as a software update, are the
 * maintenance channel's (c2d/{serial}/maint), not these.
 */
#ifndef REF_COMMANDS_H
#define REF_COMMANDS_H

#include <stddef.h>
#include <stdint.h>

#define REF_NAME_MAX 32U
/* The longest reply: an unknown command with a name and an ID of
 * REF_NAME_MAX characters each. */
#define REF_REPLY_MAX 128U

typedef enum {
    REF_CMD_PING,
    REF_CMD_UNKNOWN,
    REF_CMD_MALFORMED
} ref_cmd_t;

/* The command in cmd, and its reply in out, *out_len bytes; *out_len is 0
 * if the reply doesn't fit cap, which REF_REPLY_MAX always does. */
ref_cmd_t ref_command(const uint8_t *cmd, size_t len, uint32_t uptime_s, char *out, size_t cap,
                      size_t *out_len);

/* Seconds since the start, from the PAL's 32-bit millisecond clock,
 * which wraps after 49 days: counted on, so the application calls
 * ref_uptime_s() at least that often, as its main loop does. */
typedef struct {
    uint32_t s;
    uint32_t rem_ms;
    uint32_t last_ms;
} ref_uptime_t;

void ref_uptime_start(ref_uptime_t *u, uint32_t now_ms);
uint32_t ref_uptime_s(ref_uptime_t *u, uint32_t now_ms);

/* The command's name in the log: "ping", "unknown" or "malformed". */
const char *ref_command_name(ref_cmd_t c);

#endif /* REF_COMMANDS_H */
