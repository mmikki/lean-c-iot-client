/* The firmware that runs, as its signed header says (docs/api-design.md,
 * section 40): one build can be signed as any version. */
#ifndef RUNNING_H
#define RUNNING_H

#include <stdbool.h>

#define RUNNING_VERSION_MAX 15U   /* "255.255.65535" */

/* 'A' or 'B'; '-' if no boot loader started it. */
char running_place(void);
/* "1.3.0"; false, and empty, if no boot loader started it. */
bool running_version(char out[RUNNING_VERSION_MAX + 1U]);

#endif /* RUNNING_H */
