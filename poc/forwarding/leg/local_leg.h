/*
 * PoC-3, option C: the forwarder's local leg as our own MQTT 5 client, on
 * coreMQTT's packet codec only (no MQTT_ProcessLoop(), no context).
 *
 * It does no I/O and never reads a clock: the caller receives into
 * ll_rx_space() and calls ll_received(), sends what ll_tx() gives and calls
 * ll_sent(), and passes the time in. So the unit tests and the fuzz target
 * drive it with byte arrays, and the caller decides what a socket is.
 *
 * What it does that libmosquitto 2.0 can't: it never acknowledges a QoS 1
 * message by itself. The caller calls ll_ack() when the cloud has it, so a
 * crash of the forwarder loses nothing, and the broker holds the rest back
 * at Receive Maximum (the window) instead of the forwarder ceasing to read.
 *
 * Scope: MQTT 5 on coreMQTT 5.x; one subscription, QoS 1 at most; no will,
 * no authentication (a Unix socket or loopback, FWD-4).
 */
#ifndef LOCAL_LEG_H
#define LOCAL_LEG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef LL_RX_MAX
#define LL_RX_MAX 4608U          /* the largest packet taken: Maximum Packet Size */
#endif
#define LL_TX_MAX 384U           /* CONNECT, SUBSCRIBE, or 64 PUBACKs and a PINGREQ */
#define LL_CONNECT_TIMEOUT_MS 5000U

typedef enum {
    LL_IDLE,         /* no connection */
    LL_CONNECTING,   /* CONNECT sent, waiting for CONNACK */
    LL_SUBSCRIBING,  /* no session at the broker: SUBSCRIBE sent */
    LL_READY,
} ll_state_t;

typedef enum {
    LL_OK = 0,
    LL_E_ARG,        /* the caller's mistake, e.g. ll_ack() while idle */
    LL_E_PROTOCOL,   /* malformed, or not allowed here: the connection is over */
    LL_E_REFUSED,    /* CONNACK or SUBACK with a failure reason */
    LL_E_TOO_LARGE,  /* larger than LL_RX_MAX, despite Maximum Packet Size */
    LL_E_OVERRUN,    /* more QoS 1 unacknowledged than Receive Maximum */
    LL_E_TX_FULL,    /* the caller hasn't sent what ll_tx() gave */
    LL_E_TIMEOUT,    /* no CONNACK, or no PINGRESP */
    LL_E_SERVER,     /* the broker sent DISCONNECT */
} ll_err_t;

typedef struct {
    uint16_t packet_id;   /* 0 for QoS 0 */
    uint8_t qos;
    bool dup;
    bool retain;
    const char *topic;    /* not terminated */
    uint16_t topic_len;
    const uint8_t *payload;
    size_t payload_len;
} ll_msg_t;

typedef struct {
    const char *client_id;
    const char *filter;          /* subscribed with QoS 1 when there is no session */
    uint32_t session_expiry_s;
    uint16_t receive_max;        /* the forwarder's window */
    uint16_t keep_alive_s;
    /* Called inside ll_received(). The message points into the receive
     * buffer: copy what is kept. A QoS 1 message stays unacknowledged
     * until ll_ack(). */
    void (*on_message)(void *ctx, const ll_msg_t *m);
    void (*on_ready)(void *ctx, bool session_present);
    void *ctx;
} ll_config_t;

typedef struct {
    ll_config_t cfg;
    ll_state_t state;
    ll_err_t error;              /* why the last connection ended */
    uint16_t unacked;            /* QoS 1 delivered, not yet ll_ack()ed */
    uint16_t sub_id;
    bool ping_out;
    uint32_t opened_ms, last_tx_ms, ping_ms;
    size_t rx_len, tx_len;
    uint8_t rx[LL_RX_MAX];
    uint8_t tx[LL_TX_MAX];
} ll_t;

void ll_init(ll_t *l, const ll_config_t *cfg);

/* A new connection is open: queue CONNECT. */
ll_err_t ll_open(ll_t *l, uint32_t now_ms);

/* Bytes arrived in ll_rx_space(): handle every whole packet. Anything but
 * LL_OK ends the connection (ll_close() is done). */
uint8_t *ll_rx_space(ll_t *l, size_t *room);
ll_err_t ll_received(ll_t *l, size_t n, uint32_t now_ms);

/* The cloud has a QoS 1 message: queue its PUBACK. */
ll_err_t ll_ack(ll_t *l, uint16_t packet_id, uint32_t now_ms);

/* Keep-alive and the CONNACK timeout. *next_ms: when to call again. */
ll_err_t ll_tick(ll_t *l, uint32_t now_ms, uint32_t *next_ms);

/* What to send, and how much of it was. */
const uint8_t *ll_tx(const ll_t *l, size_t *len);
void ll_sent(ll_t *l, size_t n);

/* A graceful end: queue DISCONNECT (the session stays). */
ll_err_t ll_disconnect(ll_t *l);

/* The connection is gone: forget it. Unacknowledged messages come again
 * after the next CONNACK, with DUP set. */
void ll_close(ll_t *l, ll_err_t why);

#endif
