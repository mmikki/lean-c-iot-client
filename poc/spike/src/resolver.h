/*
 * Spike: name resolution without blocking (EVT-5, D-13), the Linux PAL's
 * part. c-ares runs inside the event loop, without a thread:
 * - its sockets join the loop's poll() set (resolver_poll_fds);
 * - its timeouts join the loop's deadline (resolver_next_ms);
 * - what poll() reports goes back to it (resolver_process).
 * The answer arrives in a callback inside resolver_process().
 *
 * IPv4 only, like the spike's transport.
 */
#ifndef SPIKE_RESOLVER_H
#define SPIKE_RESOLVER_H

#include <netinet/in.h>
#include <poll.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RESOLVER_MAX_FDS 4

typedef enum {
    RESOLVER_IDLE,
    RESOLVER_BUSY,
    RESOLVER_DONE,     /* address is set */
    RESOLVER_FAILED,   /* status is c-ares's error */
} resolver_state_t;

typedef struct {
    const char *servers;    /* "ip:port,...": the client's own DNS servers; NULL: the system's */
    uint32_t timeout_ms;    /* per try; 0: c-ares's default */
    uint32_t tries;         /* 0: c-ares's default */
} resolver_config_t;

typedef struct {
    struct ares_channeldata *channel;
    resolver_state_t state;
    int status;             /* ARES_SUCCESS or the error */
    struct in_addr address;
    struct {
        int fd;
        short events;
    } fds[RESOLVER_MAX_FDS];
    size_t nfds;
} resolver_t;

/* Once at start. Returns 0, or -1 with resolver.error logged. */
int resolver_init(resolver_t *r, const resolver_config_t *cfg);

/* Start looking up name. A name that is an IPv4 address is done at once. */
void resolver_start(resolver_t *r, const char *name);

/* Abandon a lookup in progress. */
void resolver_cancel(resolver_t *r);

/* Add c-ares's sockets to the poll set; returns how many were added. */
size_t resolver_poll_fds(const resolver_t *r, struct pollfd *out, size_t max);

/* Hand c-ares what poll() reported, and run its timeouts. */
void resolver_process(resolver_t *r, const struct pollfd *fds, size_t n);

/* When c-ares next needs to run for its timeouts: false if it doesn't. */
bool resolver_next_ms(const resolver_t *r, uint32_t now, uint32_t *at);

const char *resolver_error(int status);

void resolver_free(resolver_t *r);

/* c-ares's heap: bytes now, the peak, and the number of allocations. */
void resolver_heap(size_t *now, size_t *peak, size_t *allocs);
size_t resolver_heap_largest(void);   /* the largest single allocation */

#endif /* SPIKE_RESOLVER_H */
