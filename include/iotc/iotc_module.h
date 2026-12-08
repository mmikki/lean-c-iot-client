/*
 * lean-c-iot-client: the module interface. Optional modules, such as
 * registration (REG-1), hook into the client here, besides using the public
 * API (CLOUD-4, architecture D-18). docs/api-design.md, section 4.5.
 *
 * Everything here runs in the client's loop.
 */
#ifndef IOTC_MODULE_H
#define IOTC_MODULE_H

#include "iotc.h"

typedef struct iotc_module {
    const char *name;
    /* Any hook may be NULL. */
    void (*on_connected)(struct iotc_module *m, bool session_present);
    void (*on_disconnected)(struct iotc_module *m);
    void (*on_event)(struct iotc_module *m, const iotc_event_t *e);
    /* Do what is due at now_ms; return the module's next deadline, which
     * the loop includes in its own (EVT-3). */
    uint32_t (*on_step)(struct iotc_module *m, uint32_t now_ms);
    struct iotc_module *next_;  /* the client's */
    bool gate_closed_;          /* the client's */
} iotc_module_t;

/* Before the first step. Modules are called in the order attached. */
iotc_status_t iotc_attach(iotc_t *c, iotc_module_t *m);

/* A module's own publish: passes the gate, and doesn't queue. */
iotc_status_t iotc_module_publish(iotc_t *c, const iotc_module_t *m, const iotc_msg_t *msg, uint32_t *id);

/* The gate on the application's publishes (REG-8). Closed: iotc_publish()
 * fails at once with IOTC_E_GATED, and a publish already queued fails when
 * its turn comes. The gate is open only when every module that closed it
 * has opened it again. */
void iotc_module_gate(iotc_t *c, iotc_module_t *m, bool open);

/* --- For the client's own sections and domains (REG-10, CFG-8) -------------- */

/* Log levels at run time (the debug domain, CFG-8): the most detailed level
 * logged for a log module (docs/log-events.md, "Modules"), or
 * IOTC_LOG_LEVEL_OFF. A level more detailed than the build kept (LOG-3)
 * logs what the build kept. log_module 0 sets every module. Every module
 * starts at the build's IOTC_LOG_LEVEL. IOTC_E_ARG for an unknown module
 * or level. */
#define IOTC_LOG_LEVEL_OFF (-1)
iotc_status_t iotc_module_log_level(iotc_t *c, uint8_t log_module, int level);
int iotc_module_get_log_level(const iotc_t *c, uint8_t log_module);

/* MQTT settings that take effect from the next connection (the mqtt
 * domain, CFG-3, CFG-8). */
typedef struct {
    uint16_t keep_alive_s;
    iotc_backoff_t backoff;     /* every field set: none is a default here */
} iotc_mqtt_settings_t;

/* The settings the next connection will use: those set below, or else the
 * ones in use, iotc_init()'s after its defaults and the profile's limits. */
void iotc_module_mqtt_settings(const iotc_t *c, iotc_mqtt_settings_t *out);
/* Checked as iotc_init() checks its configuration, and against the
 * profile's keep-alive limits, without changing them: IOTC_E_ARG, and
 * nothing set, if any is wrong. Taken when the next connection starts;
 * the backoff then starts again from its base. */
iotc_status_t iotc_module_set_mqtt(iotc_t *c, const iotc_mqtt_settings_t *s);

/* The connection, for the registration's client section (REG-10). */
typedef struct {
    uint8_t mqtt_version;       /* 4 (3.1.1) or 5 */
    uint16_t tls_version;       /* 0x0303 (1.2) or 0x0304 (1.3); 0 before a handshake */
    uint32_t max_packet;        /* the largest packet the client receives (MQTT-8) */
} iotc_conn_info_t;
void iotc_module_conn_info(const iotc_t *c, iotc_conn_info_t *out);

#endif /* IOTC_MODULE_H */
