/*
 * lean-c-iot-client: configuration reconciliation, the second
 * configuration model (docs/config-reconciliation.md). Optional, beside the
 * registration module (REG-1), which then registers the device and
 * carries this module's announcement in its config section instead of the
 * simple model's domains.
 *
 * Each domain's content is deterministic CBOR, kept in the PAL's storage
 * as records written whole (pal_store_write() must be atomic for them).
 * The cloud changes a domain only from the state it expects; a technician
 * may edit one on the device with a licence, and the cloud learns of it.
 * Messages are at QoS 0, acknowledged by the application, on
 * c2d/{serial}/cfg/# and d2c/{serial}/cfg/<type>.
 *
 * Everything here runs in the client's task: in a callback, or between
 * iotc_step() calls.
 */
#ifndef IOTC_RECON_H
#define IOTC_RECON_H

#include "iotc.h"
#include "iotc_json.h"
#include "iotc_module.h"
#include "iotc_reg.h"
#include "recon/recon_device.h"

/* A domain the firmware has: its schema version now, and the
 * application's handlers. */
typedef struct {
    const char *name;           /* [a-z][a-z0-9_]*, at most RECON_NAME_BYTES */
    uint32_t schema;            /* the firmware's version of its schema, from 1 */
    /* Is content, deterministic CBOR already, valid in schema? The empty
     * map is valid in every schema (2.4). NULL: any content is. */
    bool (*valid)(void *ctx, uint32_t schema, const uint8_t *content, size_t len);
    /* The domain's content to use: at start, and after each change from
     * the cloud or local edit. Can't fail: what valid() took, it takes. */
    void (*apply)(void *ctx, const uint8_t *content, size_t len);
    /* At start, a content of an older schema, from before a firmware
     * update (2.7): its length converted into out, or -1. NULL, or -1: the
     * domain starts again from the empty map. */
    long (*convert)(void *ctx, uint32_t from, const uint8_t *in, size_t len, uint8_t *out, size_t cap);
    /* The content a new device starts with: NULL, the empty map (2.4). */
    const uint8_t *initial;
    size_t initial_len;
    void *ctx;
} iotc_recon_domain_t;

/* The integrator's licence verifier (2.8): RECON_OK and the licence ID,
 * or why not. recon/recon_psa.h has an example, on ECDSA P-256. */
typedef recon_result_t (*iotc_recon_verify_fn)(void *ctx, const uint8_t *licence, size_t len, const char *serial,
                                               const char *domain, uint64_t now, uint8_t *id, size_t cap,
                                               size_t *id_len);

/* The client's own domains, before the application's: debug, the log
 * levels at run time, and mqtt, the keep-alive and the backoff from the
 * next connection (api/schemas/recon/domains/). The application's may not
 * take their names. */
#define RECON_OWN_DOMAINS 2U

typedef struct {
    const iotc_recon_domain_t *domains;     /* kept, not copied */
    size_t n_domains;                       /* at most RECON_MAX_DOMAINS - RECON_OWN_DOMAINS */
    iotc_recon_verify_fn verify;            /* NULL: every local edit is refused */
    void *verify_ctx;
    uint32_t resend_ms;                     /* 0: IOTC_RECON_RESEND_MS */
    uint32_t fallback_span_ms;              /* 0: IOTC_MQTT_FALLBACK_SPAN_MS. Shorter only for tests */
    uint32_t storage_retry_ms;              /* 0: IOTC_RECON_STORAGE_MIN_MS. Shorter only for tests */
    uint32_t change_every_ms;               /* 0: RECON_CHANGE_EVERY_S. Shorter only for tests */
} iotc_recon_config_t;

/* What isn't acknowledged goes again after this long (2.3). */
#ifndef IOTC_RECON_RESEND_MS
#define IOTC_RECON_RESEND_MS 10000U

/* The fallback (step 19; config-reconciliation.md, 2.5): after so many
 * attempts in a row that got past TLS but whose CONNECT wasn't accepted,
 * spread over at least so long, the mqtt domain goes back to the content
 * before. The span keeps a server that ends a few connections quickly,
 * one in an attacker's hands for a while, from taking a change back
 * (#8). */
#ifndef IOTC_MQTT_FALLBACK_TRIES
#define IOTC_MQTT_FALLBACK_TRIES 3U
#endif
#ifndef IOTC_MQTT_FALLBACK_SPAN_MS
#define IOTC_MQTT_FALLBACK_SPAN_MS 1800000U
#endif
#endif

/* When storage refuses the start's writes, the start is tried again after
 * the first, then after twice as long each time, up to the second: a
 * failing flash is written at most 24 times a day. */
#ifndef IOTC_RECON_STORAGE_MIN_MS
#define IOTC_RECON_STORAGE_MIN_MS 60000U
#endif
#ifndef IOTC_RECON_STORAGE_MAX_MS
#define IOTC_RECON_STORAGE_MAX_MS 3600000U
#endif

/* The longest of the module's topics: c2d/{serial}/cfg/audit/ack. */
#define IOTC_RECON_TOPIC_LEN (IOTC_SERIAL_MAX + sizeof("c2d//cfg/audit/ack"))

typedef enum {
    IOTC_RECON_OFFLINE,
    IOTC_RECON_SUBSCRIBING,     /* connected: subscribing, or waiting for the gate (registration) */
    IOTC_RECON_ONLINE           /* reporting */
} iotc_recon_state_t;

/* The module. Its storage is the application's, as the client's is; its
 * fields are private, and may change in any release. */
typedef struct iotc_recon {
    iotc_module_t m;            /* first: the hooks get it */
    iotc_t *c;
    iotc_recon_config_t cfg;
    iotc_recon_state_t state;
    recon_hooks_t hooks;
    recon_device_t dev;

    iotc_sub_t sub;
    char filter[IOTC_RECON_TOPIC_LEN];  /* c2d/{serial}/cfg/# */
    char topic[IOTC_RECON_TOPIC_LEN];   /* d2c/{serial}/cfg/<type>, the one being sent */
    size_t prefix_len;                  /* of d2c/{serial}/cfg/ */
    bool subscribe;                     /* subscribe at subscribe_ms */
    uint32_t subscribe_ms;
    uint32_t resend_ms;                 /* ONLINE: when the resend timer fires */
    bool answered;                      /* the registration answered stored or hold, on this connection */
    bool passed;                        /* so was this attempt's: its end doesn't count */
    bool accepted;                      /* this attempt's CONNECT was: its end doesn't count */
    bool with_registration;             /* the registration's model: answers pass the mqtt domain */
    uint8_t failures;                   /* attempts in a row, past TLS, not accepted: in RAM */
    iotc_reason_t last_failure;         /* the last of them */
    uint32_t first_failure_ms;          /* when the first of them ended */
    bool owed;                          /* something couldn't be sent: again at retry_ms */
    bool too_small_said;                /* recon.failed server_too_small, on this connection */
    uint32_t retry_ms;
    uint32_t storage_wait_ms;           /* storage refused the start's writes: the wait now; 0: it took them */
    uint32_t storage_ms;                /* when the start is tried again */
    iotc_mqtt_settings_t builtin;       /* the client's, before the mqtt domain */
    /* The limits (CMD-4), in RAM: storing them would wear the flash too. */
    int8_t changes[RECON_MAX_DOMAINS];  /* that each domain may still take, by its slot; -1: one owed for off */
    uint8_t answers;                    /* messages that may still go */
    bool waits;                         /* changes are dropped, and no quiet time since: config_waits */
    uint32_t change_ms;                 /* since when the next change is saved up for, in every domain */
    uint32_t answer_ms;                 /* since when the next answer is */
    uint32_t dropped_ms;                /* the last change dropped */
    uint32_t dropped_said_ms;           /* when the log said so */
} iotc_recon_t;

/* After iotc_init(), before the first step. Checks the configuration
 * (IOTC_E_ARG) and that the topics and messages fit the client's buffers
 * and the profile (IOTC_E_TOO_LARGE); starts the device from the PAL's
 * storage, adds the firmware's new domains, converts those of an older
 * schema, applies each, and attaches itself as a module.
 *
 * Storage that refuses the writes, full or failing, doesn't fail the
 * start, so the device can still be reached and repaired: each domain is
 * applied as storage has it, or from its initial content, and
 * recon.failed says `storage`. The module then reports nothing, takes no
 * change and refuses local edits, as it couldn't keep them, and tries the
 * start again (IOTC_RECON_STORAGE_MIN_MS); once storage takes it, each
 * domain is applied again and the module goes on, without a restart. */
iotc_status_t iotc_recon_init(iotc_recon_t *r, iotc_t *c, const iotc_recon_config_t *cfg);

/* The registration's config section (REG-10, RCN-4): the device's
 * limits, as the cloud checks a change against them (2.11), and `state`,
 * the digest of its domains, with the module as ctx, started before
 * registration; with ctx NULL, the limits alone. */
iotc_status_t iotc_recon_announce(iotc_json_writer_t *w, void *ctx);

/* For iotc_reg_config_t's model: the announcement. Registration need not
 * wait for the module, which reports only once the gate is open. Taken,
 * the mqtt domain's content passes its trial when the registration is
 * answered; without it, when a connection is established (RCN-22). */
iotc_reg_model_t iotc_recon_model(iotc_recon_t *r);

/* A technician's edit of a domain, with a licence (2.8); now is the time,
 * in seconds since the epoch; reason the tool's code, or -1. Applied, kept
 * and reported, or refused with why. */
recon_result_t iotc_recon_local_edit(iotc_recon_t *r, const char *domain, const uint8_t *content, size_t len,
                                     const uint8_t *licence, size_t licence_len, uint64_t now, int32_t reason);

/* A domain's content, read from storage into buf: its length, or -1. */
long iotc_recon_content(iotc_recon_t *r, const char *domain, uint8_t *buf, size_t cap);

iotc_recon_state_t iotc_recon_state(const iotc_recon_t *r);

#endif /* IOTC_RECON_H */
