/*
 * An example driver for a modem, for the health report's `cellular` part
 * (HLT-6; docs/api-design.md, section 49.8): it asks and listens as
 * Quectel's BG95 manual says, and passes on what the modem said
 * (iotc/iotc_health_modem.h). An example, not a product's driver: it only
 * watches, for the data connection with the ID 1, which something else
 * opens. Whoever writes a driver starts here, and keeps the rules of
 * docs/health-report.md, section 3.
 *
 * Text in and commands out only: no clock, no serial port and no task of
 * its own. On Linux those are app/linux/ref_tty.h.
 */
#ifndef REF_MODEM_H
#define REF_MODEM_H

#include <stdbool.h>
#include <stdint.h>

#include "iotc/iotc_health_modem.h"

#define REF_MODEM_ANSWER_S 5U       /* each command here is answered within 300 ms, says the manual */
#define REF_MODEM_SIGNAL_S 300U     /* the levels, at least so often */
#define REF_MODEM_SIGNAL_MIN_S 60U  /* and at most, when the radio is on anyway */

typedef struct {
    iotc_health_modem_t *part;
    iotc_health_modem_state_t now;
    uint32_t to_ask;                /* a bit for each command that is to be sent */
    uint8_t asked;                  /* the one on its way; REF_MODEM_NONE */
    uint32_t asked_s;
    uint32_t signal_s;              /* when the levels were last asked for */
    uint16_t band;
    bool by_4g;                     /* registered so, as last told */
    bool by_2g;
    bool heard;                     /* it has answered since it started */
    bool refused;                   /* the network refused, and why isn't asked yet */
} ref_modem_t;

void ref_modem_start(ref_modem_t *d, iotc_health_modem_t *part, uint32_t now_s);

/* The next command to send, without its line end, or NULL: nothing now.
 * Call again after each line, and at least each second. */
const char *ref_modem_command(ref_modem_t *d, uint32_t now_s);

/* A line from the modem, without its line end. */
void ref_modem_line(ref_modem_t *d, const char *line);

/* The modem's port has gone, as on USB when the modem starts anew. */
void ref_modem_gone(ref_modem_t *d);

/* The client has sent or received something, so the radio is on: a good
 * moment to read the levels. */
void ref_modem_radio_on(ref_modem_t *d, uint32_t now_s);

#endif /* REF_MODEM_H */
