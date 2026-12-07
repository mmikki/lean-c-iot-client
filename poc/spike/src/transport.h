/*
 * Spike: a non-blocking TLS transport for coreMQTT (TransportInterface_t),
 * on Mbed TLS 4.1 over a non-blocking TCP socket.
 *
 * PoC-2's rules, which keep coreMQTT from waiting, still hold:
 * - send and writev take a whole MQTT packet into a fixed queue of
 *   plaintext, or fail (-1) and take nothing. They never return 0. The
 *   queue goes into mbedtls_ssl_write() when the socket takes data; when
 *   Mbed TLS says WANT_WRITE, the same bytes are given again later, as it
 *   requires.
 * - recv returns what Mbed TLS has decrypted now, or 0.
 *
 * And two new ones:
 * - The handshake runs one Mbed TLS state per call of
 *   transport_handshake_step(), so the loop does other work, and sees each
 *   step's time (EVT-4). With restartable ECC (identity.c), a state's ECC
 *   work may take several calls: MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS.
 * - Mbed TLS may hold a whole record that poll() can no longer see:
 *   transport_rx_pending() tells the loop to run again without waiting.
 *
 * The replay mode for the connect step (mqtt_conn.c) is PoC-2's.
 */
#ifndef SPIKE_TRANSPORT_H
#define SPIKE_TRANSPORT_H

#include <netinet/in.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <mbedtls/ssl.h>

#include "transport_interface.h"

#ifndef SPIKE_TX_QUEUE_SIZE
#define SPIKE_TX_QUEUE_SIZE 2048
#endif

typedef struct {
    const uint8_t *rx;    /* bytes recv returns, in order */
    size_t rx_len, rx_pos;
    size_t tx_discard;    /* bytes send and writev still discard */
} transport_replay_t;

struct NetworkContext {
    int fd;
    bool failed;                  /* every call fails until the next connect */
    bool want_write;              /* Mbed TLS waits for the socket to take data */
    int tls_error;                /* the last Mbed TLS error, for the log */
    int sys_errno;                /* the socket's errno behind a NET error */
    mbedtls_ssl_context ssl;
    uint8_t tx[SPIKE_TX_QUEUE_SIZE];   /* plaintext, whole MQTT packets */
    size_t tx_len;
    size_t recv_chunk;            /* TEST ONLY: at most this many bytes per socket read; 0: no limit */
    uint64_t rx_bytes;            /* plaintext bytes received */
    uint64_t wire_rx, wire_tx;    /* bytes on the socket, TLS included */
    uint32_t wire_reads;          /* recv() calls that returned data */
    uint32_t hs_max_us;           /* the longest handshake step this connection */
    int hs_max_state;             /* the Mbed TLS state it ran (enum mbedtls_ssl_states) */
    unsigned handshake_steps;
    unsigned ecc_steps;           /* steps that ended with CRYPTO_IN_PROGRESS (restartable ECC) */
    uint32_t ecc_step_max_us;     /* the longest of those */
    uint64_t hs_busy_us;          /* the handshake steps' time, summed: the CPU it took */
    transport_replay_t *replay;   /* set only during the connect step */
};

typedef struct NetworkContext NetworkContext_t;

/* conf must outlive the transport. Returns 0, or -1. */
int transport_init(NetworkContext_t *n, const mbedtls_ssl_config *conf, const char *server_name,
                   size_t recv_chunk);

/* Start a TCP connection without waiting. Returns 0, or -1. */
int transport_connect(NetworkContext_t *n, const struct in_addr *address, uint16_t port);

/* After the socket is writable: 0 when connected, or -1. */
int transport_connected(NetworkContext_t *n);

typedef enum {
    TRANSPORT_HS_DONE,      /* the handshake is complete */
    TRANSPORT_HS_AGAIN,     /* a step was done: call again without waiting */
    TRANSPORT_HS_WAIT,      /* wait for the socket */
    TRANSPORT_HS_FAILED,    /* see tls_error and transport_verify_result() */
} transport_hs_t;

/* One state of the TLS handshake. */
transport_hs_t transport_handshake_step(NetworkContext_t *n);

uint32_t transport_verify_result(const NetworkContext_t *n);

/* Write as much of the queue as the socket takes now. Returns 0, or -1. */
int transport_flush(NetworkContext_t *n);

bool transport_tx_pending(const NetworkContext_t *n);
size_t transport_tx_room(const NetworkContext_t *n);

/* Mbed TLS holds received data that poll() cannot see. */
bool transport_rx_pending(const NetworkContext_t *n);

/* Send TLS close_notify, if the socket takes it now, and close. */
void transport_shutdown(NetworkContext_t *n);

void transport_close(NetworkContext_t *n);

int32_t transport_recv(NetworkContext_t *n, void *buffer, size_t len);
int32_t transport_send(NetworkContext_t *n, const void *buffer, size_t len);
int32_t transport_writev(NetworkContext_t *n, TransportOutVector_t *vectors, size_t count);

/* The replay mode, in mqtt_conn.c. */
int32_t transport_replay_recv(transport_replay_t *r, void *buffer, size_t len);
int32_t transport_replay_writev(transport_replay_t *r, size_t len);

#endif /* SPIKE_TRANSPORT_H */
