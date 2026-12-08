/*
 * The log event as a JSON line, with the contract's names (LOG-2,
 * docs/log-events.md): what the Linux PAL prints, and a FreeRTOS PAL in
 * QEMU, and what scripts/log_decode.py makes of a compact record
 * (iotc_log_compact.h), so the two read the same.
 *
 *     {"level":"info","module":"core","event":"conn.state","state":"connected","reason":"none"}
 *
 * A number without a name in this build is written as one: an event as
 * "0x01FF", a key as "k99", a named value as its number. A field that
 * doesn't fit is left out whole, and the line ends ,"truncated":true.
 * tiny-test-harness reads such lines as a device's structured log.
 */
#ifndef IOTC_LOG_JSON_H
#define IOTC_LOG_JSON_H

#include <stddef.h>

#include "iotc_pal.h"

/* Write e's line into buf, without a line end, NUL-terminated. Returns its
 * length. cap must be at least IOTC_LOG_JSON_MIN. */
#define IOTC_LOG_JSON_MIN 128U
size_t iotc_log_json(char *buf, size_t cap, const iotc_log_event_t *e);

#endif /* IOTC_LOG_JSON_H */
