/*
 * A fake PAL for unit tests (TEST-1, EVT-7): a clock the test sets, a
 * scripted resolver and socket, a counter of wake-ups, a log that keeps
 * events, and random bytes from a counter. Nothing touches the OS.
 */
#ifndef FAKE_PAL_H
#define FAKE_PAL_H

#include "iotc_pal.h"

#define FAKE_PAL_BUF 4096
#define FAKE_PAL_LOG 32

struct iotc_pal {
    uint32_t now_ms;
    unsigned int wakes;
    unsigned int locks;         /* held now */

    /* Resolver: the next pal_resolve_poll() result, and the address. */
    int resolve_result;
    iotc_addr_t resolved;
    char resolving[128];

    /* Socket: what connect_poll() returns; bytes the "server" has sent
     * (rx), and what the client sent (tx). send_room limits one send. */
    bool connecting;
    int connect_result;
    uint16_t port;
    uint8_t rx[FAKE_PAL_BUF];
    size_t rx_len, rx_pos;
    bool rx_closed;
    uint8_t tx[FAKE_PAL_BUF];
    size_t tx_len;
    size_t send_room;           /* 0: unlimited */
    bool closed;

    /* pal_wait(): the last call, and how far it moves the clock. */
    uint32_t waited_until;
    unsigned int waited_want;

    uint8_t next_random;
    bool wall_time_known;
    int64_t wall_time;

    iotc_log_event_t log[FAKE_PAL_LOG];
    unsigned int n_log;

    const char *model;          /* pal_device_info(): NULL writes nothing */
};

void fake_pal_init(iotc_pal_t *p);
/* Bytes the "server" sends next. */
void fake_pal_server_sends(iotc_pal_t *p, const void *data, size_t len);
/* The index of the first logged event with this name, or -1. */
int fake_pal_find_log(const iotc_pal_t *p, const char *event);

#endif /* FAKE_PAL_H */
