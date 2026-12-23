/*
 * The lowest security counter that may start (docs/api-design.md, 40.7): a
 * page of the flash that is only ever added to. Each raise is one row, and
 * the highest whole one counts. The page is never erased, so a power cut
 * can't lose the number, and it can be raised 512 times.
 *
 * In ordinary flash, as here, firmware that was taken over could erase it. A
 * product keeps it where only the boot loader can write.
 */
#ifndef COUNTER_H
#define COUNTER_H

#include <stdbool.h>
#include <stdint.h>

/* false if the flash can't be read. A new device's is 0. */
bool counter_get(uint32_t *value);

#endif /* COUNTER_H */
