/*
 * PoC-2: structured log events, one JSON object per line on stderr, which
 * tiny-test-harness reads (requirements, LOG-1, LOG-2).
 */
#ifndef POC_LOG_H
#define POC_LOG_H

#include <stddef.h>

/* log_event("mqtt.connack", "\"session_present\":%s", "true") prints
 * {"event":"mqtt.connack","session_present":true}. fields may be NULL.
 * POC_SIZE_ONLY (the code-size build, size/): no logging, and no format
 * strings in the firmware. */
#if defined(POC_SIZE_ONLY)
#define log_event(...) ((void) 0)
#else
void log_event(const char *event, const char *fields, ...)
    __attribute__((format(printf, 2, 3)));
#endif

/* text as a JSON string, quotes included, cut to at most max bytes. */
const char *log_json_string(char *out, size_t out_size, const char *text, size_t len);

/* coreMQTT's own messages (core_mqtt_config.h), as coremqtt.error and
 * coremqtt.warn events. */
void log_coremqtt_error(const char *format, ...) __attribute__((format(printf, 1, 2)));
void log_coremqtt_warn(const char *format, ...) __attribute__((format(printf, 1, 2)));

#endif /* POC_LOG_H */
