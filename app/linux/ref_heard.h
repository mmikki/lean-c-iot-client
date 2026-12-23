/*
 * What iotc-ref leaves for iotc-monitor (docs/api-design.md, section 39): in
 * the unit's folder in memory, $RUNTIME_DIRECTORY/heard, when the cloud last
 * answered, in seconds since the start of the system. "off" if iotc-ref
 * doesn't ask: silence then means nothing. No file: nothing was heard
 * since the start, whatever the reason.
 */
#ifndef REF_HEARD_H
#define REF_HEARD_H

#include <stdbool.h>

#include "ref_monitor.h"

/* At the start of the program. asks: with --monitor-check. record:
 * iotc-monitor's, or NULL. *rec: its restarts in a row, all 0 if none. true if
 * one of them was just now: nothing was heard since. */
bool ref_heard_open(bool asks, const char *record, ref_monitor_rec_t *rec);

/* The cloud answered. */
void ref_heard_now(void);

#endif /* REF_HEARD_H */
