/*
 * The log contract's names (LOG-2), for a PAL that prints them, such as
 * Linux's JSON lines, and for the tests. Made from iotc_log_ids.h. A PAL
 * that doesn't link it prints numbers (iotc_log_compact.h), and
 * scripts/log_decode.py names them on the host (LOG-3).
 */
#ifndef IOTC_LOG_NAMES_H
#define IOTC_LOG_NAMES_H

#include <stdint.h>

#include "iotc_pal.h"

/* Each returns NULL for a number the contract doesn't know. */
const char *iotc_log_level_name(iotc_log_level_t level);
const char *iotc_log_module_name(uint8_t module);
const char *iotc_log_event_name(uint16_t id);
const char *iotc_log_key_name(uint8_t key);
/* The name of a value of the key's vocabulary; NULL if the key has none. */
const char *iotc_log_value_name(uint8_t key, uint32_t value);

/* The other way, for tests and tools: 0 if the contract has no such name. */
uint16_t iotc_log_event_id(const char *name);
uint8_t iotc_log_key_id(const char *name);

#endif /* IOTC_LOG_NAMES_H */
