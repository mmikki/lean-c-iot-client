/*
 * lean-c-iot-client: the public API. docs/api-design.md, section 4.
 *
 * Where each call may come from (api-design.md, section 3):
 * - iotc_init() and iotc_step(): the client's task only.
 * - iotc_connect(), iotc_disconnect(), iotc_publish(), iotc_subscribe(),
 *   iotc_unsubscribe(): any task, and callbacks. They check their
 *   arguments at once, then queue the work for the loop (API-2).
 * - iotc_state(), iotc_stats(), iotc_serial(): any task.
 * - Callbacks run in the loop, and must return quickly (EVT-6).
 *
 * The client never allocates, and never copies a payload (API-5): a buffer
 * given to iotc_publish() stays the application's, unchanged, until its
 * IOTC_EV_PUBLISHED event; an iotc_sub_t stays valid until unsubscribed.
 */
#ifndef IOTC_H
#define IOTC_H

#include "iotc_config.h"
#include "iotc_profile.h"
#include "iotc_types.h"

/* The library's version, as CMakeLists.txt's project() has it: the
 * registration's client section reports it (REG-10). */
#define IOTC_VERSION "0.10.0"

/* The client. Its storage is the application's: the complete type, with its
 * size from iotc_config.h, is in iotc_private.h, included at the end of this
 * file. Its fields are private. */
typedef struct iotc iotc_t;

/* --- Configuration ---------------------------------------------------------- */

/* The device's identity in its PKCS#11 token (ID-1, ID-9, Q-9). */
typedef struct {
    const char *module_path;    /* the token's library on Linux; NULL when linked in */
    const char *token_label;
    const char *key_label;      /* the key, and the IDevID with the same CKA_ID */
    const char *pin;            /* NULL if the token needs none; never logged */
} iotc_identity_config_t;

/* Trust anchors for the server's certificate, DER, several (TLS-4, TLS-7):
 * at least one, or iotc_init() returns IOTC_E_ARG. Kept, not copied: they
 * must last as long as the client. */
typedef struct {
    const iotc_blob_t *anchors;
    size_t n_anchors;
    /* The names the server may have, when `host` isn't the one in its
     * certificate: one of two gateways behind one address, each with a
     * certificate of its own (TLS-12). With any here, the certificate needs
     * one of them, and `host` counts no more: it is what the device looks up
     * and sends as SNI. DNS names in the certificate's subjectAltName,
     * whole, in either case, without wildcards. A NULL or empty name is
     * IOTC_E_ARG. Kept, not copied, as the anchors are. n_names 0: `host`. */
    const char *const *names;
    size_t n_names;
} iotc_trust_t;

/* Reconnect delays (CONN-3, CONN-9, CONN-10). After a refusal the limit
 * starts at refused_ms and doubles with each refusal in a row, up to
 * refused_max_ms; the delay is drawn between half the limit and the limit.
 * A connection that stays up stable_ms, or a restart, starts it again. */
typedef struct {
    uint32_t base_ms;           /* the first delay */
    uint32_t max_ms;            /* the longest normal delay */
    uint32_t stable_ms;         /* connected this long: the delay resets */
    uint32_t refused_ms;        /* after a refusal that retrying won't fix: the first limit */
    uint32_t refused_max_ms;    /* the refused delay's largest limit, at most IOTC_REFUSED_CAP_MS */
} iotc_backoff_t;

/* However the integrator or the cloud sets it, a refused device tries
 * again within a day: shutting a device out is never irreversible
 * (CONN-10; docs/cloud-guide.md, section 8). Not a setting. */
#define IOTC_REFUSED_CAP_MS 86400000U

/* The will message (MQTT-9): what the server publishes for the device
 * when its connection ends without a DISCONNECT, such as a lost link. Sent
 * in every CONNECT; iotc_disconnect()'s DISCONNECT discards it. The
 * client keeps the pointer: the will, its topic and its payload must
 * outlive the client. iotc_init() checks it as a publish (MQTT-10), and
 * that CONNECT with it fits the buffer: IOTC_E_ARG or IOTC_E_TOO_LARGE.
 * With the registration module, the server sends it whether or not the
 * device was registered. */
typedef struct {
    const char *topic;
    const uint8_t *payload;
    size_t payload_len;
    uint8_t qos;
    bool retain;
} iotc_will_t;

/* How much the application may publish (MQTT-12; api-design.md, section 54):
 * a fault that publishes without end gets IOTC_E_RATE from iotc_publish(),
 * instead of a connection, and a server, full of its messages. The forwarder
 * counts too; the modules' own messages don't. What isn't used is saved, for
 * reserve_s seconds at most, so a burst may go at once. 0: the default, from
 * iotc_config.h. IOTC_NO_LIMIT: none. */
#define IOTC_NO_LIMIT UINT32_MAX

typedef struct {
    uint32_t messages_per_s;
    uint32_t bytes_per_s;       /* topics and payloads */
    uint32_t reserve_s;
} iotc_publish_limit_t;

typedef struct iotc_event iotc_event_t;
typedef void (*iotc_event_fn)(void *ctx, const iotc_event_t *e);

typedef struct {
    const char *host;                   /* CONN-1 */
    uint16_t port;
    const iotc_profile_t *profile;      /* iotc_profile_aws_iot(), iotc_profile_generic() */
    const char *client_id;              /* NULL: the IDevID's serialNumber (ID-10) */
    iotc_identity_config_t identity;
    iotc_trust_t trust;
    uint16_t keep_alive_s;              /* CONN-2; the mqtt domain can change it (CFG-8) */
    bool clean_session;                 /* MQTT-7 */
    uint32_t session_expiry_s;          /* MQTT 5; with 3.1.1 the server decides */
    iotc_backoff_t backoff;
    const iotc_will_t *will;            /* or NULL */
    iotc_event_fn on_event;             /* section 4.4 */
    void *event_ctx;
    iotc_publish_limit_t limit;         /* what the application may publish (MQTT-12) */
} iotc_config_t;

/* --- Lifecycle ---------------------------------------------------------------- */

/* The client's task. Opens the identity and checks it (ID-12), so a
 * certificate chain that can't work fails here with IOTC_E_IDENTITY, not at
 * every connection. */
iotc_status_t iotc_init(iotc_t *c, const iotc_config_t *cfg, iotc_pal_t *pal);

/* Any task. Connect, and stay connected, reconnecting with backoff, until
 * iotc_disconnect(), which sends DISCONNECT and stops (CONN-3, CONN-6). */
iotc_status_t iotc_connect(iotc_t *c);
iotc_status_t iotc_disconnect(iotc_t *c);

/* The client's task only. Does what is due at now_ms, and sets *next_ms to
 * the next deadline (EVT-3): now_ms itself when there is more to do at once.
 * coreMQTT's clock has no context, so the core keeps the step's time in one
 * static variable: every client in a program must be stepped from the same
 * task (api-design.md, section 12, decision 2). */
iotc_status_t iotc_step(iotc_t *c, uint32_t now_ms, uint32_t *next_ms);

/* The client's task only. What the loop's wait should wait for, besides the
 * deadline: IOTC_WAIT_READ and IOTC_WAIT_WRITE from iotc_pal.h.
 *
 *     for (;;) {
 *         uint32_t next;
 *         iotc_step(&client, pal_now_ms(pal), &next);
 *         pal_wait(pal, next, iotc_wait_for(&client));
 *     }
 */
unsigned int iotc_wait_for(const iotc_t *c);

/* --- State ---------------------------------------------------------------------- */

/* The connection's states (architecture, section 4.4). */
typedef enum {
    IOTC_IDLE,
    IOTC_RESOLVING,
    IOTC_TCP_CONNECTING,
    IOTC_TLS_HANDSHAKE,
    IOTC_MQTT_CONNECTING,
    IOTC_CONNECTED,
    IOTC_DISCONNECTING,
    IOTC_BACKOFF
} iotc_conn_state_t;

/* Why a connection failed, ended, or something was refused: one vocabulary
 * for the application, the logs and the tests (CONN-5). */
typedef enum {
    IOTC_REASON_NONE,
    IOTC_REASON_RESOLVE,            /* name resolution failed or timed out */
    IOTC_REASON_TCP,                /* TCP connect failed or timed out */
    IOTC_REASON_TLS,                /* the handshake failed: see tls_error */
    IOTC_REASON_TLS_VERIFY,         /* the server's certificate failed verification, or isn't for a server */
    IOTC_REASON_TLS_ALERT,          /* a fatal alert that isn't a refusal: see tls_error */
    IOTC_REASON_IDENTITY,           /* the token or its key failed */
    IOTC_REASON_CONNACK_REFUSED,    /* see reason_code */
    IOTC_REASON_CONNACK_TIMEOUT,
    IOTC_REASON_LOST,               /* the connection broke */
    IOTC_REASON_PING_TIMEOUT,       /* no PINGRESP (CONN-2) */
    IOTC_REASON_SERVER_DISCONNECT,  /* the server's DISCONNECT: see reason_code */
    IOTC_REASON_REFUSED,            /* a refused operation (CONN-9) */
    IOTC_REASON_APP,                /* the application's iotc_disconnect() */
    IOTC_REASON_TLS_REFUSED,        /* a fatal alert refusing the client's certificate or access (CONN-10) */
    IOTC_REASON_TLS_MEMORY,         /* Mbed TLS's pool, IOTC_TLS_POOL, ran out */
    IOTC_REASON_TLS_RECORD          /* the server sent more at once than the TLS receive buffer holds */
} iotc_reason_t;

/* How many values iotc_reason_t has, IOTC_REASON_NONE among them. */
#define IOTC_REASONS 17

/* Counters (LOG-5) and the loop's timing (EVT-8), from iotc_init() on. */
typedef struct {
    uint32_t connects;              /* attempts, from a lookup on */
    uint32_t connect_failures;      /* attempts that never reached CONNECTED */
    uint32_t published;             /* messages sent, at QoS 1 once acknowledged; the modules' too */
    uint32_t received;
    uint32_t dropped;               /* too large to receive (MQTT-8) */
    uint32_t gated;                 /* received while the gate was shut, and dropped (REG-15) */
    uint32_t connected_s;           /* total time connected, the connection now included */
    uint32_t steps;
    uint32_t last_step_us;          /* iotc_step()'s time, to the PAL clock's ms */
    uint32_t longest_step_us;
    uint32_t not_published;         /* taken, then refused, failed or expired: with published, every
                                     * IOTC_EV_PUBLISHED */
    /* Attempts and connections ended, by iotc_reason_t. Together they are
     * connects, less one while there is an attempt or a connection. */
    uint32_t ended[IOTC_REASONS];
    uint32_t over_limit;            /* refused with IOTC_E_RATE (MQTT-12): never taken, so in neither of
                                     * published and not_published */
} iotc_stats_t;

/* The longest and the shortest since the last iotc_peaks_take(). 0: not
 * measured; a wait of less than 1 ms counts as 1. */
typedef struct {
    uint32_t rtt_min_ms;            /* from a PINGREQ to its PINGRESP */
    uint32_t rtt_max_ms;
    uint32_t ack_max_ms;            /* from a QoS 1 publish, as last sent, to its PUBACK; one that never
                                     * came counts as the wait for it, IOTC_ACK_TIMEOUT_MS */
    uint32_t longest_step_us;       /* as iotc_stats_t's: 0 is less than the clock can tell */
} iotc_peaks_t;

/* Any task. No lock: from another task than the client's, each of
 * iotc_stats()'s numbers is whole, but not all may be from the same step. */
iotc_conn_state_t iotc_state(const iotc_t *c);
void iotc_stats(const iotc_t *c, iotc_stats_t *out);
/* The client's task only. Gives the peaks and starts new ones, so it has one
 * caller: a module that reports them, or else the application. */
void iotc_peaks_take(iotc_t *c, iotc_peaks_t *out);
/* The IDevID's subject serialNumber (ID-10), after iotc_init(). */
const char *iotc_serial(const iotc_t *c);

/* --- Publish and subscribe ------------------------------------------------------ */

/* MQTT 5's publish properties the client knows (FWD-13; api-design.md,
 * section 20). The MQTT 3.1.1 build has none: iotc_publish() refuses them. */
typedef struct {
    const char *content_type;           /* UTF-8, not terminated; NULL: none */
    uint16_t content_type_len;          /* at most IOTC_CONTENT_TYPE_MAX */
    uint8_t payload_format;             /* 0: bytes, the default, not sent; 1: UTF-8 */
    uint32_t expiry_s;                  /* 0: none. Counts down from iotc_publish() */
} iotc_props_t;

typedef struct {
    const char *topic;
    uint16_t topic_len;
    const uint8_t *payload;
    size_t payload_len;
    uint8_t qos;                        /* 0 or 1 (MQTT-3) */
    bool retain;
    const iotc_props_t *props;          /* NULL: none. Kept as the payload is */
} iotc_msg_t;

/* Any task. Checks at once and queues; *id names the publish in its
 * IOTC_EV_PUBLISHED event (API-4). IOTC_E_GATED while a module holds the
 * application's publishes (REG-8). IOTC_E_RATE over iotc_config_t's limit
 * (MQTT-12): the message isn't taken; try later, or do without it.
 * A QoS 1 publish without its PUBACK when the connection ends, with a persistent session, is kept and sent again,
 * also not before the gate opens: with registration, while the device is
 * held, its result can take as long as the hold. props->expiry_s limits it. */
iotc_status_t iotc_publish(iotc_t *c, const iotc_msg_t *m, uint32_t *id);

/* A received message. Valid only during the call. */
typedef struct {
    const uint8_t *topic;
    uint16_t topic_len;
    const uint8_t *payload;
    size_t payload_len;
    uint8_t qos;
    bool retain;
    bool dup;
    const iotc_props_t *props;          /* NULL when it has none of them */
} iotc_rx_msg_t;

typedef void (*iotc_msg_fn)(void *ctx, const iotc_rx_msg_t *m);

/* MQTT 5's Retain Handling: when the server sends the retained messages
 * that match a subscription. */
typedef enum {
    IOTC_RETAIN_SEND = 0,           /* at each SUBSCRIBE: MQTT's default, and 3.1.1's only way */
    IOTC_RETAIN_SEND_IF_NEW = 1,    /* only if the subscription didn't exist, as after a kept session */
    IOTC_RETAIN_DONT_SEND = 2       /* never */
} iotc_retain_handling_t;

/* A subscription. The application keeps it; the client keeps the pointer,
 * and subscribes again after a lost session (MQTT-6). A message goes to the
 * first subscription, in the order subscribed, whose filter matches. The
 * retain options are MQTT 5's: the MQTT 3.1.1 build refuses any but 0. */
typedef struct iotc_sub {
    const char *filter;                 /* wildcards allowed (MQTT-4) */
    uint8_t qos;
    iotc_msg_fn on_message;
    void *ctx;
    uint8_t retain_handling;            /* iotc_retain_handling_t: 0 is IOTC_RETAIN_SEND */
    bool retain_as_published;           /* m->retain as published, not only for messages sent at SUBSCRIBE */
    /* With registration, a message that arrives while the gate is shut,
     * before the cloud has answered `stored` or while it holds or refuses
     * the device, is dropped (REG-15). Marked for maintenance, a
     * subscription's messages pass once the connection is held: a software
     * update or a restart for a device the cloud holds. */
    bool while_held;
    bool module_;                       /* the client's: a module's, which passes the gate */
    struct iotc_sub *next_;             /* the client's */
} iotc_sub_t;

/* Any task. The result comes as IOTC_EV_SUBSCRIBED or IOTC_EV_UNSUBSCRIBED. */
iotc_status_t iotc_subscribe(iotc_t *c, iotc_sub_t *s);
iotc_status_t iotc_unsubscribe(iotc_t *c, iotc_sub_t *s);

/* --- Events ------------------------------------------------------------------------ */

typedef enum {
    IOTC_EV_STATE,          /* state */
    IOTC_EV_CONNECTED,      /* connected */
    IOTC_EV_DISCONNECTED,   /* disconnected */
    IOTC_EV_PUBLISHED,      /* published */
    IOTC_EV_SUBSCRIBED,     /* subscription */
    IOTC_EV_UNSUBSCRIBED,   /* subscription */
    IOTC_EV_REFUSED,        /* refused */
    IOTC_EV_DROPPED         /* dropped */
} iotc_event_type_t;

typedef enum {
    IOTC_PUB_SENT,          /* QoS 0: handed to TLS */
    IOTC_PUB_ACKNOWLEDGED,  /* QoS 1: PUBACK */
    IOTC_PUB_REFUSED,       /* PUBACK with a failure reason code */
    IOTC_PUB_FAILED,        /* not sent, or not known to have arrived: why says which */
    IOTC_PUB_EXPIRED        /* its expiry ran out before it could go: not sent */
} iotc_pub_result_t;

/* Why a publish or a subscription failed, by the client's own judgement
 * (MQTT-11; cloud-interop.md, question 1): the event's why. Each says
 * whether it may pass later. It carries nothing of the server's: the
 * server's word, when it gave one, is in server. A module may change when
 * it tries again by it, never what it sends. A kept QoS 1 publish that
 * can't go again after a reconnect, too large for the new server or not
 * allowed by it, is given back this way, its place freed: not held. */
typedef enum {
    IOTC_FAIL_NONE = 0,     /* not failed, or refused by the server: see server */
    IOTC_FAIL_GATED,        /* a module holds the application's publishes (REG-8): passes once it opens */
    IOTC_FAIL_DISCONNECTED, /* no connection when its turn came, or it ended before the answer: passes on a connection */
    IOTC_FAIL_SEND,         /* the transport failed as it went, and the connection with it: passes on the next */
    IOTC_FAIL_SESSION_LOST, /* in flight when a clean session ended: it may have arrived, so sent again it may come twice */
    IOTC_FAIL_TOO_LARGE,    /* over the server's Maximum Packet Size or the send buffer: not on this connection */
    IOTC_FAIL_NOT_ALLOWED   /* QoS 1, retain or a wildcard the server's CONNACK doesn't allow: not on this connection */
} iotc_fail_t;

typedef enum {
    IOTC_OP_PUBLISH,
    IOTC_OP_SUBSCRIBE,
    IOTC_OP_UNSUBSCRIBE
} iotc_operation_t;

/* The server's reason, from MQTT 5 (MQTT-1). With MQTT 3.1.1, only a
 * refused CONNECT's or SUBSCRIBE's code, as MQTT 5's: 0x80 for any refused
 * SUBSCRIBE. */
typedef struct {
    uint8_t code;
    const char *string;     /* valid during the callback; may be NULL */
    uint16_t string_len;
} iotc_server_reason_t;

struct iotc_event {
    iotc_event_type_t type;
    union {
        struct { iotc_conn_state_t state; iotc_reason_t reason; } state;
        /* max_packet: the server's limit; with MQTT 3.1.1, MQTT's own.
         * receive_max: the QoS 1 publishes the server takes unacknowledged,
         * which the client keeps to; 65535 if it sets none, and with 3.1.1. */
        struct { bool session_present; uint32_t max_packet; uint16_t receive_max; } connected;
        struct {
            iotc_reason_t reason;
            iotc_server_reason_t server;
            int32_t tls_error;          /* Mbed TLS's code; with TLS_ALERT and TLS_REFUSED, the alert's number */
            uint32_t retry_in_ms;
        } disconnected;
        /* why: an iotc_fail_t, IOTC_FAIL_NONE unless failed. In what was
         * padding, so that no field moves and the event keeps its size. */
        struct { uint32_t id; iotc_pub_result_t result; iotc_server_reason_t server; uint8_t why; } published;
        struct { iotc_sub_t *sub; bool ok; uint8_t granted_qos; uint8_t why; iotc_server_reason_t server; } subscription;
        struct { iotc_operation_t operation; iotc_server_reason_t server; } refused;
        struct { size_t packet_len; } dropped;
    } u;
};

#include "iotc_private.h"

#endif /* IOTC_H */
