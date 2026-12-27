/*
 * The example driver for a modem (app/ref_modem.h) on a serial port: a task
 * of its own, as a modem may take its time to answer, and the client's loop
 * doesn't wait for it (docs/api-design.md, section 49.6).
 */
#ifndef REF_TTY_H
#define REF_TTY_H

#include <stdbool.h>

#include "iotc/iotc_health_modem.h"

/* device: such as /dev/ttyUSB2. If it isn't there, or goes, as a modem's on
 * USB does when the modem starts anew, it is opened when it is back.
 * part: after iotc_health_modem_init(). false: no thread. */
bool ref_tty_start(const char *device, iotc_health_modem_t *part);

/* The client's loop: the server has answered, so the radio is on. */
void ref_tty_radio_on(void);

/* Before the platform goes. Returns when the task has ended: at once. */
void ref_tty_stop(void);

#endif /* REF_TTY_H */
