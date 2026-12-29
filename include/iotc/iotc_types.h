/*
 * lean-c-iot-client: types every public header shares.
 * docs/api-design.md, section 4.1.
 */
#ifndef IOTC_TYPES_H
#define IOTC_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Every function that can fail returns one of these (API-3). */
typedef enum {
    IOTC_OK = 0,        /* done, or queued */
    IOTC_E_ARG,         /* an argument is wrong (MQTT-10 for topics) */
    IOTC_E_STATE,       /* not possible in this state */
    IOTC_E_FULL,        /* the command queue or the QoS 1 slots are full (MQTT-5) */
    IOTC_E_TOO_LARGE,   /* doesn't fit its buffer */
    IOTC_E_GATED,       /* a module holds the application's publishes (REG-8) */
    IOTC_E_IDENTITY,    /* the identity can't work (ID-12) */
    IOTC_E_NOT_FOUND,   /* no such value, such as a JSON path */
    IOTC_E_FORMAT,      /* received data doesn't parse, or has the wrong type */
    IOTC_E_INTERNAL,    /* a bug: logged with its place */
    IOTC_E_RATE         /* the application publishes more than iotc_config_t's limit (MQTT-12) */
} iotc_status_t;

/* The status's name, such as "IOTC_E_FULL", for logs and tests. */
const char *iotc_status_name(iotc_status_t s);

/* The platform layer: each PAL defines the struct (pal/include/iotc_pal.h).
 * Declared here once, because C99 allows a typedef only once. */
typedef struct iotc_pal iotc_pal_t;

/* A span of bytes the caller owns. */
typedef struct {
    const uint8_t *data;
    size_t len;
} iotc_blob_t;

#endif /* IOTC_TYPES_H */
