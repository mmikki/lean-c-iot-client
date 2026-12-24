/*
 * What the boot loader tells the firmware that it starts, in RAM that has one
 * address in all versions (docs/api-design.md, section 41), as the firmware
 * can't read the counter's page itself. It is only told: the boot loader never
 * reads it back, and checks everything itself at the next start.
 *
 * A boot loader stays for the device's life, so a later firmware must go on
 * understanding this form of it. A new form gets a new HANDOVER_MAGIC.
 */
#ifndef HANDOVER_H
#define HANDOVER_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t counter;   /* the lowest security counter that may start */
    bool room;          /* it can still be raised */
} handover_t;

void handover_leave(const handover_t *h);
/* false if no boot loader left one. */
bool handover_get(handover_t *h);

#endif /* HANDOVER_H */
