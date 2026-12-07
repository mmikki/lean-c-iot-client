/*
 * PoC-1: what the shared code needs from each platform.
 */
#ifndef POC_PLATFORM_H
#define POC_PLATFORM_H

#include <stdint.h>

/* A monotonic clock in microseconds, for measurements only. */
uint64_t poc_now_us(void);

#endif /* POC_PLATFORM_H */
