/*
 * Times in the core: 32-bit milliseconds from the PAL's clock, which wraps
 * after 49 days. Every comparison goes through these, so it is right across
 * the wrap (architecture, section 4.1). Valid while the two times are less
 * than 2^31 ms (24 days) apart.
 */
#ifndef IOTC_TIME_H
#define IOTC_TIME_H

#include <stdbool.h>
#include <stdint.h>

/* Whether now is at or past deadline. */
static inline bool iotc_time_reached(uint32_t now, uint32_t deadline)
{
    return (int32_t)(now - deadline) >= 0;
}

/* The earlier of two deadlines. */
static inline uint32_t iotc_time_earlier(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) <= 0 ? a : b;
}

/* Milliseconds from now until deadline; 0 if it has passed. */
static inline uint32_t iotc_time_until(uint32_t now, uint32_t deadline)
{
    return iotc_time_reached(now, deadline) ? 0U : deadline - now;
}

#endif /* IOTC_TIME_H */
