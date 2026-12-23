/*
 * systemd's notifications (sd_notify(3)), for iotc-ref's unit
 * (iotc-ref.service): one datagram each, so without libsystemd. Without
 * systemd, or a unit that asks for none, nothing is sent.
 */
#ifndef REF_NOTIFY_H
#define REF_NOTIFY_H

#include <stdint.h>

/* From NOTIFY_SOCKET, WATCHDOG_USEC and WATCHDOG_PID: how often to feed
 * the service's watchdog, in ms, a third of its limit; 0: it has none. */
uint32_t ref_notify_open(void);

/* The service has started: the unit's Type=notify waits for it. */
void ref_notify_ready(void);

/* The main loop has done its work: from there only, never from a timer. */
void ref_notify_feed(void);

#endif /* REF_NOTIFY_H */
