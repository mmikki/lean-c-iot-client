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

#endif /* IOTC_MODULE_H */
