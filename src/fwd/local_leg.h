/*
 * The forwarder's local leg (api-design.md, section 18): an MQTT 5 client
 * of the local broker, on coreMQTT's packet codec only. PoC-3's
 * local_leg.c, completed (poc/forwarding/README.md, findings 35 to 43).
 *
 * It does no I/O and never reads a clock. The caller receives into
 * iotc_leg_rx_space() and calls iotc_leg_received(), sends what
 * iotc_leg_tx() gives and calls iotc_leg_sent(), and passes the time in.
 * So the unit tests and the fuzz target drive it with bytes, and the
 * platform decides what a socket is.
 *
 * Up, from the broker: one subscription, QoS 1 at most. It never
 * acknowledges a QoS 1 message by itself: the caller calls iotc_leg_ack()
 * when the cloud has it, so a crash of the forwarder loses nothing, and
 * the broker holds the rest back at Receive Maximum, the window.
 *
 * Down, to the broker: QoS 0 and 1 publishes. A QoS 1 publish keeps its
 * packet ID until the broker's PUBACK, across a reconnect that keeps the
 * session, when the caller sends it again with the same ID.
 *
 * Its memory is the caller's (iotc_leg_config_t): it allocates nothing.
 * Not thread-safe: the client's task calls it.
 */
#ifndef IOTC_LOCAL_LEG_H
#define IOTC_LOCAL_LEG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "iotc/iotc_fwd.h"

#define IOTC_LEG_CONNECT_TIMEOUT_MS 5000U   /* for CONNACK, and SUBACK after it */
/* The send buffer beyond the largest down publish: CONNECT, SUBSCRIBE and a
 * few PUBACKs at once. */
#define IOTC_LEG_TX_SPARE 512U
/* A publish's packet beyond its topic and payload: the fixed header (5),
 * the topic's length (2), the packet ID (2) and the properties (the
 * broker may add some, such as a Message Expiry or User Properties,
 * which count against the Maximum Packet Size the leg announces). */
#define IOTC_LEG_PUBLISH_OVERHEAD 9U
/* The most a down publish's own properties take (FWD-13): the payload
 * format (2), the message expiry (5), the content type (3 and its bytes),
 * and the property length (at most 2 for this much). */
#define IOTC_LEG_PROPS_MAX (IOTC_CONTENT_TYPE_MAX + 12U)

/* What a call says. Only IOTC_LEG_ENDED ends the connection. */
typedef enum {
    IOTC_LEG_OK,
    IOTC_LEG_ARG,       /* the caller's mistake, or not now: nothing done */
    IOTC_LEG_TX_FULL,   /* no room to send it yet: call again after iotc_leg_sent() */
    IOTC_LEG_FULL,      /* QoS 1 down: as many in flight as out_max or the broker's Receive Maximum */
    IOTC_LEG_TOO_LARGE, /* a publish larger than the broker's Maximum Packet Size, or the send buffer */
    IOTC_LEG_NO_RETAIN, /* a retained publish, and the broker has no retain (Retain Available 0) */
    IOTC_LEG_ENDED      /* the connection is over: iotc_leg_t's why says why */
} iotc_leg_status_t;

typedef struct {
    const char *topic;      /* not terminated */
    const uint8_t *payload;
    size_t payload_len;
    /* MQTT 5's content type, payload format and message expiry (FWD-13);
     * NULL: none. Up, read from the broker's PUBLISH, any others skipped;
     * down, sent as given, the content type within IOTC_CONTENT_TYPE_MAX. */
    const iotc_props_t *props;
    uint16_t topic_len;
    uint16_t packet_id;     /* 0 for QoS 0 */
    uint8_t qos;
    bool dup;
    bool retain;
} iotc_leg_msg_t;

typedef struct {
    const char *client_id;
    const char *username;       /* or NULL */
    const char *password;       /* or NULL */
    const char *filter;         /* subscribed with QoS 1 when there is no session */
    uint32_t session_expiry_s;
    uint16_t keep_alive_s;      /* unless the broker sets a shorter one */
    uint16_t receive_max;       /* up: the window */
    uint16_t out_max;           /* down: QoS 1 publishes in flight at most */
    /* The caller's memory, kept as long as the leg. rx_size is the Maximum
     * Packet Size the leg announces; tx_size must hold the largest down
     * publish and IOTC_LEG_TX_SPARE. out_ids has out_max entries. */
    uint8_t *rx;
    size_t rx_size;
    uint8_t *tx;
    size_t tx_size;
    uint16_t *out_ids;
    /* Called inside iotc_leg_received(). The message points into the
     * receive buffer: copy what is kept. A QoS 1 message stays
     * unacknowledged until iotc_leg_ack(). */
    void (*on_message)(void *ctx, const iotc_leg_msg_t *m);
    /* CONNACK came, and says whether the broker kept the session; called
     * before the leg is ready, and even if the connection then ends at
     * once. Without a session the broker has forgotten both directions:
     * the leg subscribes again, and forgets the down QoS 1 publishes in
     * flight, to publish again as new ones. With it, send those again with
     * their IDs, before any new one, once the leg is ready. */
    void (*on_session)(void *ctx, bool session_present);
    /* The broker's PUBACK for a down publish: a reason of 0x80 or more is
     * a refusal. Its packet ID is free again. */
    void (*on_puback)(void *ctx, uint16_t packet_id, uint8_t reason);
    void *ctx;
} iotc_leg_config_t;

/* The broker's limits, from its CONNACK; MQTT's defaults before. */
typedef struct {
    uint32_t max_packet;        /* its Maximum Packet Size */
    uint8_t max_qos;            /* its Maximum QoS: the leg needs 1 */
    uint16_t receive_max;       /* QoS 1 publishes it takes unacknowledged */
    uint16_t keep_alive_s;      /* its Server Keep Alive if shorter, or ours */
    bool retain;                /* Retain Available */
} iotc_leg_server_t;

/* The leg. Its fields are private. */
typedef struct {
    iotc_leg_config_t cfg;
    iotc_fwd_local_state_t state;
    iotc_fwd_local_why_t why;   /* why the last connection ended */
    iotc_leg_server_t server;
    uint16_t unacked;           /* up: QoS 1 delivered, not yet acknowledged */
    uint16_t n_out;             /* down: QoS 1 in flight, out_ids[0 .. n_out), oldest first */
    uint16_t n_sent;            /* of them, the first n_sent were sent on this connection */
    uint16_t next_id;
    bool ping_out;
    uint32_t opened_ms, last_tx_ms, ping_ms;
    size_t rx_len, tx_len;
} iotc_leg_t;

/* IOTC_LEG_ARG if the configuration can't work: a missing string or
 * buffer, a window or out_max of 0, or buffers too small. */
iotc_leg_status_t iotc_leg_init(iotc_leg_t *l, const iotc_leg_config_t *cfg);

/* A new connection is open: queue CONNECT. */
iotc_leg_status_t iotc_leg_open(iotc_leg_t *l, uint32_t now_ms);

/* Bytes arrived in iotc_leg_rx_space(): handle every whole packet.
 * IOTC_LEG_ENDED closes the connection. */
uint8_t *iotc_leg_rx_space(iotc_leg_t *l, size_t *room);
iotc_leg_status_t iotc_leg_received(iotc_leg_t *l, size_t n, uint32_t now_ms);

/* Up: the cloud has a QoS 1 message, so queue its PUBACK. */
iotc_leg_status_t iotc_leg_ack(iotc_leg_t *l, uint16_t packet_id, uint32_t now_ms);

/* Down, when ready: queue a publish. A new QoS 1 publish has packet_id 0
 * and gets one in *packet_id. One sent before a reconnect that kept the
 * session has its packet_id, and goes with DUP set; they go again in the
 * order first sent, and all of them before a new QoS 1 publish
 * (IOTC_LEG_ARG otherwise). */
iotc_leg_status_t iotc_leg_publish(iotc_leg_t *l, const iotc_leg_msg_t *m, uint16_t *packet_id,
                                   uint32_t now_ms);

/* Keep-alive, and the CONNACK and SUBACK timeout. *next_ms: when to call
 * again. */
iotc_leg_status_t iotc_leg_tick(iotc_leg_t *l, uint32_t now_ms, uint32_t *next_ms);

/* What to send, and how much of it was. */
const uint8_t *iotc_leg_tx(const iotc_leg_t *l, size_t *len);
void iotc_leg_sent(iotc_leg_t *l, size_t n);

/* A graceful end: queue DISCONNECT. The session stays at the broker. */
iotc_leg_status_t iotc_leg_disconnect(iotc_leg_t *l);

/* The connection is gone: forget it. Up, unacknowledged messages come
 * again after the next CONNACK, with DUP set. Down, QoS 1 publishes in
 * flight are kept, to send again if the session is. */
void iotc_leg_close(iotc_leg_t *l, iotc_fwd_local_why_t why);

#endif /* IOTC_LOCAL_LEG_H */
