/*
 * lean-c-iot-client: the registration and configuration module (REG-1 to
 * REG-12, CFG-1 to CFG-9). Optional. docs/api-design.md, section 5; the
 * messages are in api/asyncapi.yaml.
 */
#ifndef IOTC_REG_H
#define IOTC_REG_H

#include "iotc.h"
#include "iotc_json.h"
#include "iotc_module.h"

/* A section of the registration (REG-10): write the members of one JSON
 * object. The writer stops at the first overflow by itself. */
typedef iotc_status_t (*iotc_reg_section_fn)(iotc_json_writer_t *w, void *ctx);

typedef struct {
    const char *name;           /* api/schemas/register.schema.json: a lower-case name */
    iotc_reg_section_fn write;
    void *ctx;
} iotc_reg_section_t;

/* When a configuration domain takes effect (CFG-3). */
typedef enum {
    IOTC_CFG_NOW,
    IOTC_CFG_NEXT_CONNECTION
} iotc_cfg_when_t;

/* A configuration domain's handler (CFG-2). check() looks at every setting
 * and changes nothing; on refusal it sets *reason, a static string for the
 * acknowledgement. apply() applies what check() accepted, and can't fail. */
typedef struct {
    const char *name;           /* common.schema.json, domainName */
    iotc_status_t (*check)(void *ctx, const iotc_json_t *settings,
                           iotc_cfg_when_t *when, const char **reason);
    void (*apply)(void *ctx, const iotc_json_t *settings);
    void *ctx;
} iotc_cfg_domain_t;

typedef enum {
    IOTC_REG_OFFLINE,
    IOTC_REG_SUBSCRIBING,
    IOTC_REG_REGISTERING,
    IOTC_REG_REGISTERED,
    IOTC_REG_REFUSED
} iotc_reg_state_t;

typedef enum {
    IOTC_REG_EV_REGISTERED,     /* the gate is open */
    IOTC_REG_EV_REFUSED,        /* reason: the cloud's */
    IOTC_REG_EV_CONFIG,         /* domain, version, result */
    IOTC_REG_EV_UNREGISTERED    /* the connection ended; the gate is closed */
} iotc_reg_event_type_t;

typedef enum {
    IOTC_CFG_APPLIED,
    IOTC_CFG_APPLIED_NEXT_CONNECTION,
    IOTC_CFG_REFUSED
} iotc_cfg_result_t;

typedef struct {
    iotc_reg_event_type_t type;
    const char *reason;         /* REFUSED, and CONFIG when refused; valid during the call */
    const char *domain;         /* CONFIG */
    const char *version;        /* CONFIG */
    iotc_cfg_result_t result;   /* CONFIG */
} iotc_reg_event_t;

typedef void (*iotc_reg_event_fn)(void *ctx, const iotc_reg_event_t *e);

typedef struct {
    const iotc_reg_section_t *sections;     /* the application's */
    size_t n_sections;
    const iotc_cfg_domain_t *domains;       /* the application's, at most IOTC_REG_DOMAINS_MAX */
    size_t n_domains;
    uint32_t ack_timeout_ms;                /* then resend, with backoff (REG-5) */
    iotc_reg_event_fn on_event;
    void *event_ctx;
} iotc_reg_config_t;

/* The module. Its storage is the application's; the complete type comes
 * with the module (api-design.md, section 10, step 6). */
typedef struct iotc_reg iotc_reg_t;

/* Before the first step. Attaches itself as a module, closes the gate, adds
 * the client's own domains (debug, mqtt: CFG-8) and sections (client, and
 * platform through the PAL), and checks that topics and payloads fit
 * (REG-3). */
iotc_status_t iotc_reg_init(iotc_reg_t *r, iotc_t *c, const iotc_reg_config_t *cfg);

/* Any task. */
iotc_reg_state_t iotc_reg_state(const iotc_reg_t *r);

#endif /* IOTC_REG_H */
