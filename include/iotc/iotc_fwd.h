/*
 * lean-c-iot-client: the forwarding module (FWD-1 to FWD-35). Optional,
 * Linux only for now (FWD-1), built with IOTC_FWD and the client's MQTT 5
 * build. docs/api-design.md, section 18; docs/architecture.md, section 11.
 *
 * It forwards between a local MQTT broker and the cloud, on the client's
 * one connection: up from the local namespace to d2c/{serial}/fwd/, down
 * from c2d/{serial}/fwd/ to the local namespace, by rules that the local
 * file gives, or the cloud's `fwd` domain, reconciled
 * (api/schemas/recon/domains/fwd.schema.json).
 *
 * Everything here is portable. The local socket is the platform's: on
 * Linux, iotc_fwd_linux.h.
 */
#ifndef IOTC_FWD_H
#define IOTC_FWD_H

#include "iotc.h"
#include "iotc_json.h"
#include "iotc_module.h"
#include "iotc_recon.h"

/* --- Vocabularies: the log contract's names (docs/log-events.md) ------------ */

typedef enum {
    IOTC_FWD_UP,
    IOTC_FWD_DOWN
} iotc_fwd_dir_t;

/* Why a message was dropped (FWD-21). */
typedef enum {
    IOTC_FWD_DROP_QOS0_STALL,   /* QoS 0 while the cloud stalled (FWD-16) */
    IOTC_FWD_DROP_BUFFER_FULL,  /* down: the buffer was full (FWD-17) */
    IOTC_FWD_DROP_NO_RULE,      /* in a namespace, but no rule matched (FWD-9) */
    IOTC_FWD_DROP_BAD_TARGET,   /* the target topic was invalid for this message (FWD-8) */
    IOTC_FWD_DROP_TOO_LARGE,    /* larger than a side's limit (FWD-20) */
    IOTC_FWD_DROP_REFUSED,      /* the server refused it for good */
    IOTC_FWD_DROP_EXPIRED       /* its message expiry ran out while it waited (FWD-13) */
} iotc_fwd_drop_t;
#define IOTC_FWD_DROPS 7

/* What stalled the up direction (FWD-21). */
typedef enum {
    IOTC_FWD_STALL_SLOTS_FULL,  /* the window is full: the cloud is slow */
    IOTC_FWD_STALL_GATED,       /* registration holds the device's publishes (FWD-19) */
    IOTC_FWD_STALL_DISCONNECTED,/* the cloud connection is down */
    IOTC_FWD_STALL_RATE,        /* the profile's publish rate (FWD-18), or the device's limit (MQTT-12) */
    IOTC_FWD_STALL_QOS          /* the cloud takes no QoS 1 on this connection (its Maximum QoS) */
} iotc_fwd_stall_t;
#define IOTC_FWD_STALLS 5

/* The local connection (FWD-21). */
typedef enum {
    IOTC_FWD_LOCAL_IDLE,
    IOTC_FWD_LOCAL_CONNECTING,  /* the socket, then CONNECT and CONNACK */
    IOTC_FWD_LOCAL_SUBSCRIBING, /* no session at the broker: SUBSCRIBE sent */
    IOTC_FWD_LOCAL_READY
} iotc_fwd_local_state_t;

/* Why the local connection ended. */
typedef enum {
    IOTC_FWD_LOCAL_WHY_NONE,
    IOTC_FWD_LOCAL_WHY_CLOSED,      /* the broker closed it */
    IOTC_FWD_LOCAL_WHY_SOCKET,      /* connect, send or receive failed */
    IOTC_FWD_LOCAL_WHY_PROTOCOL,    /* malformed, or not allowed then */
    IOTC_FWD_LOCAL_WHY_REFUSED,     /* CONNACK or SUBACK refused */
    IOTC_FWD_LOCAL_WHY_TOO_LARGE,   /* a packet larger than the forwarder takes */
    IOTC_FWD_LOCAL_WHY_OVERRUN,     /* more unacknowledged than Receive Maximum */
    IOTC_FWD_LOCAL_WHY_TIMEOUT,     /* no CONNACK, SUBACK or PINGRESP in time */
    IOTC_FWD_LOCAL_WHY_SERVER,      /* the broker's DISCONNECT */
    IOTC_FWD_LOCAL_WHY_LIMITS       /* the broker's limits leave the forwarder nothing: Maximum QoS 0 */
} iotc_fwd_local_why_t;

/* Why a configuration or a rule set was refused (fwd.rules, fwd.failed). */
typedef enum {
    IOTC_FWD_WHY_INVALID,       /* not as the schema has it */
    IOTC_FWD_WHY_FILTER,        /* a filter isn't well formed */
    IOTC_FWD_WHY_TEMPLATE,      /* a template isn't well formed */
    IOTC_FWD_WHY_PLACEHOLDER,   /* a placeholder's level isn't in every topic the filter matches (FWD-8) */
    IOTC_FWD_WHY_OVERLAP,       /* two rules of a direction can match one topic (FWD-9) */
    IOTC_FWD_WHY_TOO_LONG,      /* a namespace and a template's fixed part exceed the profile (FWD-8) */
    IOTC_FWD_WHY_TOO_MANY,      /* more rules than max_rules (FWD-26) */
    IOTC_FWD_WHY_DUPLICATE,     /* two rules with one name (FWD-30) */
    IOTC_FWD_WHY_NAMESPACE,     /* a namespace isn't valid, or the local two overlap (FWD-7, FWD-10) */
    IOTC_FWD_WHY_WINDOW,        /* the window exceeds the client's QoS 1 slots (FWD-35) */
    IOTC_FWD_WHY_MEMORY,        /* the memory given is smaller than iotc_fwd_memory() */
    IOTC_FWD_WHY_MESSAGE_SIZE,  /* max_message exceeds the client's buffers (FWD-20) */
    IOTC_FWD_WHY_BUILD,         /* the client isn't the MQTT 5 build */
    IOTC_FWD_WHY_PUBLISH_LIMIT  /* iotc_config_t's limit isn't set: no default is right for a forwarder (FWD-36) */
} iotc_fwd_why_t;

/* --- Configuration: the integrator's, set only locally (FWD-26) -------------- */

/* The four namespaces (FWD-7). Each ends with '/'. The cloud's may hold
 * {serial}, and stay within d2c/{serial}/ and c2d/{serial}/. NULL: the
 * default, as in the comment. */
typedef struct {
    const char *local_up;       /* "cloud/out/": the forwarder reads it */
    const char *local_down;     /* "cloud/in/": the forwarder publishes there */
    const char *cloud_up;       /* "d2c/{serial}/fwd/" */
    const char *cloud_down;     /* "c2d/{serial}/fwd/" */
} iotc_fwd_namespaces_t;

/* 0 or NULL: the default in the comment. Strings are kept, not copied:
 * they must last as long as the module. */
typedef struct {
    const char *broker;             /* "unix:/run/mosquitto/mqtt.sock", or "127.0.0.1:1883" (FWD-4); required */
    const char *client_id;          /* "iotc-forwarder" */
    const char *username;           /* or NULL */
    const char *password;           /* or NULL; never logged */
    uint16_t keep_alive_s;          /* 60 */
    uint32_t session_expiry_s;      /* 604800, 7 days (FWD-14) */
    iotc_fwd_namespaces_t ns;
    uint16_t window;                /* 16: QoS 1 up in flight, at most IOTC_QOS1_SLOTS (FWD-15, FWD-35) */
    uint32_t down_buffer;           /* 262144 bytes (FWD-17) */
    uint32_t max_message;           /* 16384 bytes, topic and payload; within the client's buffers (FWD-20) */
    uint16_t max_rules;             /* 32 (FWD-26) */
    uint16_t publish_per_s;         /* the profile's limit (iotc_module_publish_rate()), or none (FWD-18) */
    uint16_t app_reserved_slots;    /* 1: the client's QoS 1 slots left to the application (FR-6) */
    uint32_t stall_report_ms;       /* 100: shorter stalls aren't logged (FWD-21) */
} iotc_fwd_config_t;

/* --- Diagnostics (FWD-21, FWD-22) --------------------------------------------- */

typedef struct {
    uint32_t forwarded;
    uint32_t dropped[IOTC_FWD_DROPS];
} iotc_fwd_counts_t;

typedef struct {
    const char *name;               /* valid until the next rule set */
    iotc_fwd_dir_t dir;
    iotc_fwd_counts_t counts;       /* kept across rule sets by name (FWD-30) */
} iotc_fwd_rule_stats_t;

typedef struct {
    iotc_fwd_local_state_t local_state;
    uint32_t local_connects;
    uint32_t local_sessions_lost;   /* CONNACK without the session: the broker's losses, as a hint */
    iotc_fwd_counts_t up, down;     /* every rule, and no_rule */
    uint32_t stalls[IOTC_FWD_STALLS];       /* reported stalls, by cause */
    uint32_t stalled_ms[IOTC_FWD_STALLS];   /* their time */
    uint32_t window_full_ms;        /* the window full, any length (FWD-15) */
    uint16_t window_peak;
    uint32_t down_buffer_peak;      /* bytes */
    uint32_t latency_last_ms;       /* local receipt to the cloud's PUBACK */
    uint32_t latency_max_ms;
    uint32_t latency_hist[6];       /* <10, <100 ms, <1 s, <10 s, <100 s, more */
    /* Messages forwarded without some of their properties, which the other
     * side couldn't take: a content type longer than IOTC_CONTENT_TYPE_MAX
     * or not UTF-8, or a payload format other than 0 or 1 (FWD-13). */
    uint32_t up_props_dropped, down_props_dropped;
    /* The rule set's: its content's hash in hex, "0" for the local file's. */
    char version[2 * RECON_HASH_BYTES + 1];
    /* Up messages set aside because a connection's Maximum Packet Size was
     * below them, though the profile's wasn't: each waited for the next
     * connection (cloud-interop.md, question 2). */
    uint32_t over_server;
    /* Up messages with a retain rule set aside because a connection kept no
     * retained messages (Retain Available 0): each waited for the next
     * connection, rather than go without its flag (cloud-interop.md,
     * question 4). Retained QoS 0 can't wait: it counts as qos0_stall. */
    uint32_t no_retain;
} iotc_fwd_stats_t;

/* --- The module ---------------------------------------------------------------- */

/* Its parts in the caller's memory: the local leg, the rules, the slots,
 * the down buffer (iotc_fwd_memory()). */
struct iotc_fwd_mem;

/* The module. Its storage is the application's, as the client's is; its
 * fields are private, and may change in any release. */
typedef struct iotc_fwd {
    iotc_module_t m;                /* first: the hooks get it */
    iotc_t *c;
    iotc_fwd_config_t cfg;
    struct iotc_fwd_mem *mem;
    iotc_sub_t sub_down;            /* c2d/{serial}/fwd/# (FWD-29) */
    char topic_down[IOTC_TOPIC_MAX];
    iotc_recon_domain_t recon_domain;   /* fwd (FWD-25) */
    iotc_fwd_stats_t stats;
} iotc_fwd_t;

/* The memory iotc_fwd_init() needs for cfg: the caller's, one block,
 * aligned for any type (decided on 2026-12-11). 0 if cfg can't work. */
size_t iotc_fwd_memory(const iotc_fwd_config_t *cfg);

/* After iotc_init(), before the first step. Checks the configuration
 * whole: IOTC_E_ARG, with a fwd.failed log event that says why, for one
 * that can't work, such as a window larger than the client's QoS 1 slots
 * (FWD-35), or a client whose iotc_config_t leaves a rate of its publish
 * limit to the default (FWD-36). Attaches itself as a module, and subscribes to the cloud's down
 * namespace. Forwards nothing until it has rules and its local socket. */
iotc_status_t iotc_fwd_init(iotc_fwd_t *f, iotc_t *c, const iotc_fwd_config_t *cfg,
                            void *mem, size_t mem_len);

/* The client's task. Rules from the local file's `fwd` member, as version
 * "0" (FWD-31), checked as the remote domain is (FWD-28). *why and *rule
 * say what was refused; *rule is valid during the call, or NULL. */
iotc_status_t iotc_fwd_set_rules(iotc_fwd_t *f, const iotc_json_t *fwd,
                                 iotc_fwd_why_t *why, const char **rule);

/* The remote domain `fwd` (FWD-25), reconciled, for iotc_recon_config_t's
 * domains: its content is the rules in CBOR
 * (api/schemas/recon/domains/fwd.schema.json), with the same checks, and
 * the empty map a new device starts with is no rules (FWD-31). Before
 * iotc_recon_init(), which applies it. The rule set's version
 * (iotc_fwd_stats_t) is then the content's hash in hex. */
const iotc_recon_domain_t *iotc_fwd_recon_domain(const iotc_fwd_t *f);

/* The local leg's transport, which the platform gives (iotc_fwd_linux.h):
 * the module moves bytes, the platform the socket. */
typedef struct {
    /* Start connecting: 0, or IOTC_PAL_PENDING until connected() says. */
    int (*open)(void *ctx);
    /* 0 connected, IOTC_PAL_PENDING, or an error. */
    int (*connected)(void *ctx);
    /* As the PAL's socket: bytes (> 0), IOTC_PAL_WOULD_BLOCK, IOTC_PAL_CLOSED
     * or IOTC_PAL_ERROR. Never blocks. */
    int (*send)(void *ctx, const uint8_t *buf, size_t len);
    int (*recv)(void *ctx, uint8_t *buf, size_t len);
    void (*close)(void *ctx);
    /* What the loop's wait should watch: IOTC_WAIT_READ, IOTC_WAIT_WRITE. */
    void (*watch)(void *ctx, unsigned int want);
    void *ctx;
} iotc_fwd_transport_t;

/* The client's task, before or after the first step: start the local leg
 * on t, which is kept, not copied. */
iotc_status_t iotc_fwd_start(iotc_fwd_t *f, const iotc_fwd_transport_t *t);

/* Any task: a copy, taken under the PAL's lock. */
void iotc_fwd_stats(const iotc_fwd_t *f, iotc_fwd_stats_t *out);
/* Any task: up to n rules' counters, in the rule set's order; how many. */
size_t iotc_fwd_rule_stats(const iotc_fwd_t *f, iotc_fwd_rule_stats_t *out, size_t n);

#endif /* IOTC_FWD_H */
