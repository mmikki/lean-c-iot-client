/*
 * lean-c-iot-client: the simple configuration model (CFG-1 to CFG-10), a
 * teaching model: each configuration domain is a JSON document the cloud
 * sends whole on c2d/{serial}/config/{domain}, which the device checks,
 * applies and acknowledges, and keeps across a restart. The reconciled
 * model (iotc_recon.h) is the default, and what devices deploy;
 * docs/configuration-models.md sets the two side by side.
 *
 * A module beside registration (iotc_reg.h), as the reconciled model is:
 * it fills registration's config section with each domain's version, and
 * registration waits until its subscription is granted. Its log events
 * keep the registration module's names (docs/log-events.md, cfg.* and
 * reg.ignored). The messages are in api/asyncapi-simple.yaml.
 */
#ifndef IOTC_CFG_SIMPLE_H
#define IOTC_CFG_SIMPLE_H

#include "iotc.h"
#include "iotc_json.h"
#include "iotc_module.h"
#include "iotc_reg.h"

/* The application's domains, beside the client's own, debug and mqtt (CFG-8). */
#ifndef IOTC_CFG_SIMPLE_DOMAINS_MAX
#define IOTC_CFG_SIMPLE_DOMAINS_MAX 4
#endif
/* Acknowledgements waiting to be sent. */
#ifndef IOTC_CFG_SIMPLE_ACK_QUEUE
#define IOTC_CFG_SIMPLE_ACK_QUEUE 4
#endif
/* A domain's version: api/schemas/common.schema.json, domainVersion. */
#ifndef IOTC_CFG_SIMPLE_VERSION_MAX
#define IOTC_CFG_SIMPLE_VERSION_MAX 64
#endif

/* When a configuration domain takes effect (CFG-3). */
typedef enum {
    IOTC_CFG_NOW,
    IOTC_CFG_NEXT_CONNECTION
} iotc_cfg_when_t;

/* A configuration domain's handler (CFG-2). check() looks at every setting
 * and changes nothing; on refusal it sets *reason, a static string for the
 * acknowledgement. apply() applies what check() accepted, and can't fail;
 * version is the one the cloud sent, valid during the call. A domain
 * applied is kept across a restart, if the PAL has storage, and applied
 * again by iotc_cfg_simple_init() after the same check (CFG-6), unless
 * not_kept is set. */
typedef struct {
    const char *name;           /* common.schema.json, domainName */
    iotc_status_t (*check)(void *ctx, const iotc_json_t *settings,
                           iotc_cfg_when_t *when, const char **reason);
    void (*apply)(void *ctx, const iotc_json_t *settings, const char *version);
    void *ctx;
    bool not_kept;              /* not kept across a restart (CFG-6) */
} iotc_cfg_domain_t;

typedef enum {
    IOTC_CFG_APPLIED,
    IOTC_CFG_APPLIED_NEXT_CONNECTION,
    IOTC_CFG_REFUSED
} iotc_cfg_result_t;

/* A domain handled: received, or restored at start. */
typedef struct {
    const char *domain;
    const char *version;
    const char *reason;         /* refused: why; valid during the call */
    iotc_cfg_result_t result;
    bool restored;              /* a kept domain, at start (CFG-6) */
} iotc_cfg_event_t;

typedef void (*iotc_cfg_event_fn)(void *ctx, const iotc_cfg_event_t *e);

typedef struct {
    const iotc_cfg_domain_t *domains;       /* the application's, at most IOTC_CFG_SIMPLE_DOMAINS_MAX */
    size_t n_domains;
    iotc_cfg_event_fn on_event;             /* or NULL */
    void *event_ctx;
} iotc_cfg_simple_config_t;

/* The client's own domains and the application's. */
#define IOTC_CFG_SIMPLE_DOMAINS_ALL (2 + IOTC_CFG_SIMPLE_DOMAINS_MAX)
/* A domain's name, at most (common.schema.json). */
#define IOTC_CFG_SIMPLE_NAME_MAX 32
/* c2d/{serial}/config/+ */
#define IOTC_CFG_SIMPLE_TOPIC_LEN (IOTC_SERIAL_MAX + sizeof("c2d//config/+"))
/* An acknowledgement's payload: v, the version, the result, a reason of
 * up to 128 characters, escaped. */
#define IOTC_CFG_SIMPLE_ACK_PAYLOAD (96 + IOTC_CFG_SIMPLE_VERSION_MAX + 6 * 128)

/* A configuration domain's acknowledgement, waiting to be sent: the
 * domain arrives inside the client's read, where nothing can be sent. */
typedef struct {
    char domain[IOTC_CFG_SIMPLE_NAME_MAX + 1];
    char version[IOTC_CFG_SIMPLE_VERSION_MAX + 1];  /* the version received */
    iotc_cfg_result_t result;
    const char *reason;                             /* refused: static */
} iotc_cfg_ack_t;

/* The module. Its storage is the application's, as the client's is; its
 * fields are private, and may change in any release. */
typedef struct iotc_cfg_simple {
    iotc_module_t m;                /* first: the hooks get it */
    iotc_t *c;
    iotc_cfg_simple_config_t cfg;

    iotc_sub_t sub;                 /* c2d/{serial}/config/+ */
    char topic[IOTC_CFG_SIMPLE_TOPIC_LEN];
    bool connected;
    bool answered;                  /* the registration answered stored or hold, on this connection */
    bool subscribe;                 /* subscribe at subscribe_ms */
    uint32_t subscribe_ms;
    bool sub_refused;               /* the server won't let it read: registration refuses */

    /* Each domain's version, for the config section (CFG-4): "0" at
     * start (CFG-5). The client's two first. */
    char version[IOTC_CFG_SIMPLE_DOMAINS_ALL][IOTC_CFG_SIMPLE_VERSION_MAX + 1];
    /* The version is the one kept in the PAL's store (CFG-6). */
    bool kept[IOTC_CFG_SIMPLE_DOMAINS_ALL];
    /* The mqtt domain's defaults, for settings it leaves out: iotc_init()'s. */
    iotc_mqtt_settings_t builtin;
    /* Acknowledgements to send, oldest first (CFG-1), once registered. */
    iotc_cfg_ack_t acks[IOTC_CFG_SIMPLE_ACK_QUEUE];
    uint8_t n_acks;
    uint32_t ack_ms;                /* when to try sending them */
    char payload[IOTC_CFG_SIMPLE_ACK_PAYLOAD];
} iotc_cfg_simple_t;

/* After iotc_init(), before iotc_reg_init(), which takes its model hook
 * (iotc_cfg_simple_model()). Attaches itself as a module, adds the
 * client's own domains (debug, mqtt: CFG-8), and checks the topics against
 * the profile (REG-3): IOTC_E_ARG for a configuration that can't work,
 * IOTC_E_TOO_LARGE for a topic that doesn't fit, each with a reg.failed
 * log event. The application's domains are kept, not copied. Then applies
 * each domain the PAL kept (CFG-6): the application's handlers must be
 * ready. */
iotc_status_t iotc_cfg_simple_init(iotc_cfg_simple_t *s, iotc_t *c, const iotc_cfg_simple_config_t *cfg);

/* For iotc_reg_config_t's model: the config section, each domain's
 * version, and registration waits for the module's subscription. */
iotc_reg_model_t iotc_cfg_simple_model(iotc_cfg_simple_t *s);

#endif /* IOTC_CFG_SIMPLE_H */
