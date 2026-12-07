/*
 * Spike: the whole path in a strict event loop. PoC-2's client (coreMQTT
 * 5.0.2, MQTT 5) over Mbed TLS 4.1, with the IDevID key in a PKCS#11 token
 * (PoC-1), and backoffAlgorithm for the reconnect delays.
 *
 * The connection is a state machine (architecture, section 4.4), stepped by
 * client_step(). A step never waits: it does what the socket and the clock
 * allow now, and says when it wants to run next. Only the loop's wait, in
 * main.c, blocks. The TLS handshake is one state, stepped one Mbed TLS
 * handshake state at a time.
 *
 * The session (section 4.5): up to CLIENT_SLOTS outgoing QoS 1 messages,
 * kept until their PUBACK, and one subscription (MQTT-6).
 */
#ifndef SPIKE_CLIENT_H
#define SPIKE_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "backoff_algorithm.h"
#include "core_mqtt.h"
#include "identity.h"
#include "mqtt_conn.h"
#include "transport.h"

#define CLIENT_SLOTS 2            /* unacknowledged QoS 1 messages (MQTT-5) */
#define CLIENT_INCOMING_RECORDS 4
#define CLIENT_BUFFER_MAX 4096

typedef struct {
    const char *host;           /* IPv4 address */
    uint16_t port;
    const char *server_name;    /* checked against the server's certificate */
    const char *client_id;
    uint16_t keep_alive_s;
    bool clean_session;
    uint32_t publish_every_ms;  /* 0: publish nothing */
    const char *publish_topic;
    const char *subscribe;      /* topic filter, QoS 1 */
    size_t buffer_size;         /* coreMQTT's receive buffer */
    size_t recv_chunk;          /* TEST ONLY: bytes per socket read; 0: no limit */
    identity_config_t identity;
} client_config_t;

typedef enum {
    CLIENT_IDLE,
    CLIENT_TCP_CONNECTING,
    CLIENT_TLS_HANDSHAKE,
    CLIENT_MQTT_CONNECTING,
    CLIENT_CONNECTED,
    CLIENT_BACKOFF,
} client_state_t;

typedef struct {
    bool used;
    bool sent;           /* in coreMQTT's records, waiting for PUBACK */
    uint16_t packet_id;
    uint32_t seq;
    char payload[32];
    size_t payload_len;
} client_slot_t;

typedef struct {
    unsigned long steps_with_partial_packet;   /* MQTTNeedMoreBytes */
    unsigned long packets_in;
    unsigned long connects;
} client_stats_t;

typedef struct {
    client_config_t cfg;
    client_state_t state;
    uint32_t entered_ms;     /* when the state began */
    uint32_t deadline_ms;    /* the state's time limit, or the end of the backoff */
    uint32_t next_publish_ms;
    BackoffAlgorithmContext_t backoff;
    bool more_work;          /* run again without waiting */
    bool subscribed;
    bool server_disconnected; /* a DISCONNECT from the server */

    identity_t identity;
    NetworkContext_t net;
    MQTTContext_t mqtt;
    MQTTConnectInfo_t connect_info;
    MQTTPropBuilder_t connect_props;
    uint8_t connect_props_buf[16];
    mqtt_conn_t conn;
    uint8_t buffer[CLIENT_BUFFER_MAX];
    MQTTPubAckInfo_t outgoing[CLIENT_SLOTS];
    MQTTPubAckInfo_t incoming[CLIENT_INCOMING_RECORDS];

    client_slot_t slots[CLIENT_SLOTS];
    uint32_t seq;
    client_stats_t stats;
} client_t;

int client_init(client_t *c, const client_config_t *cfg, uint32_t now_ms);

/* What the loop should wait for: the socket (or -1) and its poll events. */
int client_poll_fd(const client_t *c, short *events);

/* Do what is due at now_ms. revents: what poll() reported for the socket.
 * Returns the time of the next deadline in *next_ms. */
void client_step(client_t *c, uint32_t now_ms, short revents, uint32_t *next_ms);

/* Send DISCONNECT and close_notify if connected, and close. */
void client_stop(client_t *c, uint32_t now_ms);

const char *client_state_name(client_state_t s);

#endif /* SPIKE_CLIENT_H */
