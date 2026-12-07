/*
 * PoC-2: a non-blocking TCP transport for coreMQTT (TransportInterface_t).
 *
 * The rules that keep coreMQTT from waiting (core_mqtt_config.h):
 * - send and writev take a whole MQTT packet into a fixed queue, or fail
 *   (-1) and take nothing. The loop writes the queue to the socket when it
 *   is writable. They never return 0, which would make coreMQTT call again
 *   until MQTT_SEND_TIMEOUT_MS. The client checks for room before it hands
 *   coreMQTT a packet to send (transport_tx_room).
 * - recv returns what the socket has now, or 0.
 *
 * It also has a replay mode for the connect step (mqtt_conn.c), in which
 * send and writev discard the CONNECT that was already sent, and recv
 * returns only the CONNACK that was already read.
 */
#ifndef POC_TRANSPORT_H
#define POC_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "transport_interface.h"

#ifndef POC_TX_QUEUE_SIZE
#define POC_TX_QUEUE_SIZE 2048
#endif

typedef struct {
    const uint8_t *rx;    /* bytes recv returns, in order */
    size_t rx_len, rx_pos;
    size_t tx_discard;    /* bytes send and writev still discard */
} transport_replay_t;

struct NetworkContext {
    int fd;
    bool failed;                  /* a socket error: every call fails */
    uint8_t tx[POC_TX_QUEUE_SIZE];
    size_t tx_len;
    size_t recv_chunk;            /* TEST ONLY: at most this many bytes per recv; 0: no limit */
    uint64_t rx_bytes;            /* bytes received so far */
    transport_replay_t *replay;   /* set only during the connect step */
};

typedef struct NetworkContext NetworkContext_t;

void transport_init(NetworkContext_t *n, size_t recv_chunk);

/* Start a TCP connection without waiting. Returns 0, or -1. */
int transport_connect(NetworkContext_t *n, const char *host, uint16_t port);

/* After the socket is writable: 0 when connected, or -1. */
int transport_connected(NetworkContext_t *n);

/* Write as much of the queue as the socket takes now. Returns 0, or -1. */
int transport_flush(NetworkContext_t *n);

bool transport_tx_pending(const NetworkContext_t *n);
size_t transport_tx_room(const NetworkContext_t *n);

void transport_close(NetworkContext_t *n);

int32_t transport_recv(NetworkContext_t *n, void *buffer, size_t len);
int32_t transport_send(NetworkContext_t *n, const void *buffer, size_t len);
int32_t transport_writev(NetworkContext_t *n, TransportOutVector_t *vectors, size_t count);

/* The replay mode, in mqtt_conn.c. */
int32_t transport_replay_recv(transport_replay_t *r, void *buffer, size_t len);
int32_t transport_replay_writev(transport_replay_t *r, size_t len);

#endif /* POC_TRANSPORT_H */
