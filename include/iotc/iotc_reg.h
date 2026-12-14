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
 * acknowledgement. apply() applies what check() accepted, and can't fail;
 * version is the one the cloud sent, valid during the call, for a domain
 * that reports which it uses (FWD-30). A domain applied is kept across a
 * restart, if the PAL has storage, and applied again by iotc_reg_init()
 * after the same check (CFG-6), unless not_kept is set. */
typedef struct {
    const char *name;           /* common.schema.json, domainName */
    iotc_status_t (*check)(void *ctx, const iotc_json_t *settings,
                           iotc_cfg_when_t *when, const char **reason);
    void (*apply)(void *ctx, const iotc_json_t *settings, const char *version);
    void *ctx;
    bool not_kept;              /* not kept across a restart (CFG-6) */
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
    IOTC_REG_EV_UNREGISTERED    /* after REGISTERED: the connection ended, and the gate is closed */
} iotc_reg_event_type_t;

typedef enum {
    IOTC_CFG_APPLIED,
    IOTC_CFG_APPLIED_NEXT_CONNECTION,
    IOTC_CFG_REFUSED
} iotc_cfg_result_t;

typedef struct {
    const char *reason;         /* REFUSED, and CONFIG when refused; valid during the call.
                                 * The cloud's as it sent it, JSON escapes and all. */
    const char *domain;         /* CONFIG */
    const char *version;        /* CONFIG */
    iotc_reg_event_type_t type;
    iotc_cfg_result_t result;   /* CONFIG */
    bool restored;              /* CONFIG: a kept domain, at start (CFG-6) */
} iotc_reg_event_t;

typedef void (*iotc_reg_event_fn)(void *ctx, const iotc_reg_event_t *e);

typedef struct {
    const iotc_reg_section_t *sections;     /* the application's */
    size_t n_sections;
    const iotc_cfg_domain_t *domains;       /* the application's, at most IOTC_REG_DOMAINS_MAX */
    size_t n_domains;
    uint32_t ack_timeout_ms;                /* then resend, with backoff (REG-5); 0: IOTC_REG_ACK_TIMEOUT_MS */
    iotc_reg_event_fn on_event;
    void *event_ctx;
    /* Another configuration model's config section, such as
     * configuration reconciliation's (iotc_recon_announce(), iotc_recon.h),
     * with config_ctx. Then the module registers only: no domains, its own
     * or the application's (n_domains 0), no config/{domain} topics, and
     * nothing kept. NULL: the simple model's domains (CFG-1 to CFG-9). */
    iotc_reg_section_fn config;
    void *config_ctx;
} iotc_reg_config_t;

/* The longest of the module's topics: c2d/{serial}/register/ack. */
#define IOTC_REG_TOPIC_LEN (IOTC_SERIAL_MAX + sizeof("c2d//register/ack"))
/* The cloud's reason for a refusal (common.schema.json, reason). */
#define IOTC_REG_REASON_MAX 128
/* The client's own domains, debug and mqtt (CFG-8), and the application's. */
#define IOTC_REG_DOMAINS_ALL (2 + IOTC_REG_DOMAINS_MAX)
/* A section's or a domain's name, at most (common.schema.json). */
#define IOTC_REG_NAME_MAX 32

/* A configuration domain's acknowledgement, waiting to be sent: the
 * domain arrives inside the client's read, where nothing can be sent. */
typedef struct {
    char domain[IOTC_REG_NAME_MAX + 1];
    char version[IOTC_REG_VERSION_MAX + 1];     /* the version received */
    iotc_cfg_result_t result;
    const char *reason;                         /* refused: static */
} iotc_reg_ack_t;

/* Resending (REG-5): the first wait for an acknowledgement, when the
 * configuration gives none, and the longest wait it doubles to. */
#ifndef IOTC_REG_ACK_TIMEOUT_MS
#define IOTC_REG_ACK_TIMEOUT_MS 10000U
#endif
#ifndef IOTC_REG_RESEND_MAX_MS
#define IOTC_REG_RESEND_MAX_MS 300000U
#endif

/* The module. Its storage is the application's, as the client's is; its
 * fields are private, and may change in any release. */
typedef struct iotc_reg {
    iotc_module_t m;                /* first: the hooks get it */
    iotc_t *c;
    iotc_reg_config_t cfg;
    iotc_reg_state_t state;

    /* What the module subscribes to (REG-4), and publishes to. */
    iotc_sub_t sub_ack;
    iotc_sub_t sub_config;
    char topic_ack[IOTC_REG_TOPIC_LEN];
    char topic_config[IOTC_REG_TOPIC_LEN];
    char topic_register[IOTC_REG_TOPIC_LEN];
    bool subscribe;                 /* subscribe what isn't held, at subscribe_ms */
    uint32_t subscribe_ms;

    /* This connection's request (REG-5). */
    char req[9];
    bool req_known;                 /* req is this connection's */
    uint32_t attempt;               /* registrations sent with it */
    uint32_t first_ms;              /* when the first went */
    uint32_t send_ms;               /* REGISTERING: when the next goes */
    uint32_t resend_limit;          /* the next wait's longest */

    /* A refusal (REG-6): nothing more on its connection, and no
     * registration on another until refused_until. */
    bool refused_here;
    bool refused_wait;
    uint32_t refused_until;
    char reason[IOTC_REG_REASON_MAX + 1];

    /* Each domain's version, for the config section (CFG-4): "0" at
     * start (CFG-5). The client's two first. */
    char version[IOTC_REG_DOMAINS_ALL][IOTC_REG_VERSION_MAX + 1];
    /* The version is the one kept in the PAL's store (CFG-6). */
    bool kept[IOTC_REG_DOMAINS_ALL];
    /* The mqtt domain's defaults, for settings it leaves out: iotc_init()'s. */
    iotc_mqtt_settings_t builtin;
    /* Acknowledgements to send, oldest first (CFG-1). */
    iotc_reg_ack_t acks[IOTC_REG_ACK_QUEUE];
    uint8_t n_acks;
    uint32_t ack_ms;                /* when to try sending them */

    /* The registration, and then, once it is stored, each configuration
     * acknowledgement in turn. */
    char payload[IOTC_REG_PAYLOAD_MAX];
} iotc_reg_t;

/* After iotc_init(), before the first step. Attaches itself as a module,
 * closes the gate, adds the client's own domains (debug, mqtt: CFG-8) and
 * sections (client, and platform through the PAL), and checks that topics
 * and payloads fit (REG-3): IOTC_E_ARG for a configuration that can't
 * work, IOTC_E_TOO_LARGE for a topic or a registration that doesn't fit,
 * each with a reg.failed log event that names what. The application's
 * sections and domains are kept, not copied. Then applies each domain the
 * PAL kept (CFG-6): the application's handlers must be ready. */
iotc_status_t iotc_reg_init(iotc_reg_t *r, iotc_t *c, const iotc_reg_config_t *cfg);

/* Any task. */
iotc_reg_state_t iotc_reg_state(const iotc_reg_t *r);

#endif /* IOTC_REG_H */
