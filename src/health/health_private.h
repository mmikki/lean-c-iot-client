/*
 * The health report's internal functions, shared between its files.
 */
#ifndef IOTC_HEALTH_PRIVATE_H
#define IOTC_HEALTH_PRIVATE_H

#include "iotc/iotc_health.h"

/* Whether name is one of the report's own parts (health.schema.json). */
bool iotc_health_reserved(const char *name);

/* Write the report into h->payload: always one, valid, within
 * IOTC_HEALTH_PAYLOAD_MAX. What doesn't fit is left out whole, and logged.
 * Marks the problems it tells, and clears h->changed. */
size_t iotc_health_write(iotc_health_t *h);

/* Log that part had no room, or failed. */
void iotc_health_left_out(const iotc_health_t *h, const char *part);

/* Under pal_lock(): the connection as it is now. asked: the device ended it
 * itself, which is no loss. */
void iotc_health_link_now(iotc_health_t *h, iotc_health_link_t type, bool up, bool asked);
/* Under pal_lock(), in the loop: what began or ended gets its time. */
void iotc_health_link_times(iotc_health_t *h);

#endif /* IOTC_HEALTH_PRIVATE_H */
