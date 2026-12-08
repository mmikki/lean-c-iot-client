/*
 * The compact log record (LOG-3, docs/log-events.md): a log event as one
 * short line of numbers, for a UART, which scripts/log_decode.py turns into
 * the JSON lines Linux prints. For a PAL to use in pal_log(); it needs no
 * names, so a build that uses it carries no log text.
 *
 *     ~I 0102 2=5 3=0
 *     ~W 0103 2=5 3=9 4=14 5=4 6=0 7=1234 8=0 9=f
 *     ~I 0105 10="broker.example.com" 11=12
 *
 * "~", the level's letter (E, W, I, D), the event ID in four hexadecimal
 * digits, then key=value for each field: numbers in decimal, t or f, or a
 * string in double quotes with \" \\ and \xNN escapes. A record that
 * doesn't fit ends with " +" in place of the fields left out.
 */
#ifndef IOTC_LOG_COMPACT_H
#define IOTC_LOG_COMPACT_H

#include <stddef.h>

#include "iotc_pal.h"

/* Write e's record into buf, without a line end, NUL-terminated. Returns
 * its length. cap must be at least IOTC_LOG_COMPACT_MIN. */
#define IOTC_LOG_COMPACT_MIN 16U
size_t iotc_log_compact(char *buf, size_t cap, const iotc_log_event_t *e);

#endif /* IOTC_LOG_COMPACT_H */
