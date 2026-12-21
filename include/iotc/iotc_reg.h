/*
 * lean-c-iot-client: the registration module (REG-1 to REG-14). Optional.
 * The gate before anything else is sent, shared by both configuration
 * models, which fill its config section through iotc_reg_model_t.
 * docs/api-design.md, section 5; the messages are in api/asyncapi.yaml.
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

/* A configuration model's place in registration: the simple model's
 * (iotc_cfg_simple_model(), iotc_cfg_simple.h) or the reconciled one's
 * (iotc_recon_model(), iotc_recon.h). Registration knows no model. */
typedef enum {
    IOTC_REG_MODEL_WAIT,        /* not yet: register later */
    IOTC_REG_MODEL_READY,       /* register now */
    IOTC_REG_MODEL_REFUSED      /* the server won't let the model read: the server's refusal */
} iotc_reg_model_state_t;

typedef struct {
    /* The registration's config section (CFG-4, RCN-4). NULL: an empty one. */
    iotc_reg_section_fn config;
    /* Whether registration can start on this connection, once its own
     * subscription is granted: a model that must receive what the cloud
     * sends once registered waits for its subscription. NULL: ready. */
    iotc_reg_model_state_t (*ready)(void *ctx);
    void *ctx;
    /* The cloud has answered `stored` or `hold` on this connection: the
     * model may report and take what the cloud sends, the gate open or
     * not (REG-13, RCN-4). Called at each such answer; the model's own
     * on_disconnected ends it. NULL: none. */
    void (*answered)(void *ctx);
} iotc_reg_model_t;

/* The gate is open in REGISTERED only (REG-8). Until the cloud answers
 * `stored`, the module asks again: in REGISTERING, HELD, and REFUSED by
 * the cloud (REG-14). REFUSED by the server, which won't let the device
 * read its answers, asks nothing more on the connection. */
typedef enum {
    IOTC_REG_OFFLINE,
    IOTC_REG_SUBSCRIBING,
    IOTC_REG_REGISTERING,
    IOTC_REG_REGISTERED,
    IOTC_REG_REFUSED,
    IOTC_REG_HELD               /* the cloud's `hold` (REG-13) */
} iotc_reg_state_t;

typedef enum {
    IOTC_REG_EV_REGISTERED,     /* `stored`: the gate is open */
    IOTC_REG_EV_REFUSED,        /* `refused`, or the server's refusal: the gate is shut. reason: why */
    IOTC_REG_EV_UNREGISTERED,   /* after REGISTERED: the connection ended, and the gate is closed */
    IOTC_REG_EV_HELD            /* `hold`: the gate is shut, configuration goes on. reason: the cloud's, or NULL */
} iotc_reg_event_type_t;

typedef struct {
    const char *reason;         /* REFUSED and HELD; valid during the call.
                                 * The cloud's as it sent it, JSON escapes and all. */
    iotc_reg_event_type_t type;
} iotc_reg_event_t;

typedef void (*iotc_reg_event_fn)(void *ctx, const iotc_reg_event_t *e);

typedef struct {
    const iotc_reg_section_t *sections;     /* the application's */
    size_t n_sections;
    iotc_reg_model_t model;                 /* the configuration model's */
    uint32_t ack_timeout_ms;                /* then resend, with backoff (REG-5); 0: IOTC_REG_ACK_TIMEOUT_MS */
    iotc_reg_event_fn on_event;
    void *event_ctx;
} iotc_reg_config_t;

/* The longest of the module's topics: c2d/{serial}/register/ack. */
#define IOTC_REG_TOPIC_LEN (IOTC_SERIAL_MAX + sizeof("c2d//register/ack"))
/* The cloud's reason for a refusal (common.schema.json, reason). */
#define IOTC_REG_REASON_MAX 128
/* A section's name, at most (common.schema.json). */
#define IOTC_REG_NAME_MAX 32

/* Asking (REG-5, REG-14): the first wait for an answer, when the
 * configuration gives none, and the longest wait it doubles to, whatever
 * the cloud answers meanwhile. */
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
    char topic_ack[IOTC_REG_TOPIC_LEN];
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

    /* The server's refusal of the module's or the model's subscription:
     * nothing more on its connection, and no registration on another until
     * refused_until. The cloud's `refused` sets none of them (REG-6). */
    bool refused_here;
    bool refused_wait;
    /* The server's limits refuse the registration or its subscription:
     * nothing more on this connection, and the next tries again (CLOUD-8,
     * MQTT-11). */
    bool limit_here;
    uint32_t refused_until;
    char reason[IOTC_REG_REASON_MAX + 1];   /* the last refusal's or hold's */

    /* The registration. */
    char payload[IOTC_REG_PAYLOAD_MAX];
} iotc_reg_t;

/* After iotc_init() and the configuration model's init, before the first
 * step. Attaches itself as a module, closes the gate, adds the client's
 * own sections (client, and platform through the PAL), and checks that
 * topics and payloads fit (REG-3): IOTC_E_ARG for a configuration that
 * can't work, IOTC_E_TOO_LARGE for a topic or a registration that doesn't
 * fit, each with a reg.failed log event that names what. The application's
 * sections are kept, not copied. */
iotc_status_t iotc_reg_init(iotc_reg_t *r, iotc_t *c, const iotc_reg_config_t *cfg);

/* Any task. */
iotc_reg_state_t iotc_reg_state(const iotc_reg_t *r);

#endif /* IOTC_REG_H */
