/*
 * The lowest security counter that may start (docs/api-design.md, 40.7), for
 * the boot loader: a page of the flash that is only ever added to. Each raise is one row, and
 * the highest whole one counts. The page is never erased, so a power cut
 * can't lose the number, and it can be raised 512 times.
 *
 * The page is hidden from the firmware (section 41), which is told the number
 * instead (handover.h). QEMU's flash only plays that: firmware that was taken
 * over could still erase it there.
 */
#ifndef COUNTER_H
#define COUNTER_H

#include <stdbool.h>
#include <stdint.h>

/* false if the flash can't be read. A new device's is 0. *room: it can still be
 * raised. */
bool counter_get(uint32_t *value, bool *room);

#endif /* COUNTER_H */
