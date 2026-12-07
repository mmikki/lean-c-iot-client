#include "resolver.h"

#include <arpa/inet.h>
#include <stdlib.h>
#include <string.h>

#include <ares.h>

#include "log.h"

/* --- c-ares's heap, counted (MEM-1) --------------------------------------- */

#define HEADER 16U   /* keeps the allocation aligned as malloc's */

static size_t heap_now, heap_peak, heap_allocs, heap_largest;

static void *count_malloc(size_t size)
{
    unsigned char *p = malloc(size + HEADER);

    if (p == NULL) {
        return NULL;
    }
    memcpy(p, &size, sizeof(size));
    heap_now += size;
    heap_allocs++;
    if (size > heap_largest) {
        heap_largest = size;
    }
    if (heap_now > heap_peak) {
        heap_peak = heap_now;
    }
    return p + HEADER;
}

static void count_free(void *ptr)
{
    size_t size;

    if (ptr == NULL) {
        return;
    }
    memcpy(&size, (unsigned char *) ptr - HEADER, sizeof(size));
    heap_now -= size;
    free((unsigned char *) ptr - HEADER);
}

static void *count_realloc(void *ptr, size_t size)
{
    void *q;
    size_t old;

    if (ptr == NULL) {
        return count_malloc(size);
    }
    memcpy(&old, (unsigned char *) ptr - HEADER, sizeof(old));
    q = count_malloc(size);
    if (q != NULL) {
        memcpy(q, ptr, old < size ? old : size);
        count_free(ptr);
    }
    return q;
}

size_t resolver_heap_largest(void)
{
    return heap_largest;
}

void resolver_heap(size_t *now, size_t *peak, size_t *allocs)
{
    *now = heap_now;
    *peak = heap_peak;
    *allocs = heap_allocs;
}

/* --- The loop's side --------------------------------------------------------- */

/* c-ares says which sockets it wants watched, and for what. */
static void on_sock_state(void *data, ares_socket_t fd, int readable, int writable)
{
    resolver_t *r = data;
    size_t i;
    short events = (short) ((readable ? POLLIN : 0) | (writable ? POLLOUT : 0));

    for (i = 0; i < r->nfds && r->fds[i].fd != fd; i++) {
    }
    if (events == 0) {
        if (i < r->nfds) {
            r->fds[i] = r->fds[--r->nfds];
        }
        return;
    }
    if (i == r->nfds) {
        if (r->nfds == RESOLVER_MAX_FDS) {
            log_event("resolver.error", "\"step\":\"too many sockets\"");
            return;
        }
        r->nfds++;
    }
    r->fds[i].fd = fd;
    r->fds[i].events = events;
}

static void on_addrinfo(void *arg, int status, int timeouts, struct ares_addrinfo *res)
{
    resolver_t *r = arg;
    const struct ares_addrinfo_node *node;

    (void) timeouts;
    if (status == ARES_ECANCELLED || status == ARES_EDESTRUCTION || r->state != RESOLVER_BUSY) {
        ares_freeaddrinfo(res);
        return;
    }
    r->status = status;
    r->state = RESOLVER_FAILED;
    for (node = res != NULL ? res->nodes : NULL; node != NULL; node = node->ai_next) {
        if (node->ai_family == AF_INET) {
            r->address = ((const struct sockaddr_in *) (const void *) node->ai_addr)->sin_addr;
            r->state = RESOLVER_DONE;
            break;
        }
    }
    if (status == ARES_SUCCESS && r->state == RESOLVER_FAILED) {
        r->status = ARES_ENODATA;   /* a name with no IPv4 address */
    }
    ares_freeaddrinfo(res);
}

int resolver_init(resolver_t *r, const resolver_config_t *cfg)
{
    struct ares_options options;
    int mask = ARES_OPT_SOCK_STATE_CB;
    int status;

    memset(r, 0, sizeof(*r));
    memset(&options, 0, sizeof(options));
    status = ares_library_init_mem(ARES_LIB_INIT_ALL, count_malloc, count_free, count_realloc);
    if (status != ARES_SUCCESS) {
        log_event("resolver.error", "\"step\":\"library init\",\"status\":\"%s\"", ares_strerror(status));
        return -1;
    }
    options.sock_state_cb = on_sock_state;
    options.sock_state_cb_data = r;
    if (cfg->timeout_ms > 0U) {
        options.timeout = (int) cfg->timeout_ms;
        mask |= ARES_OPT_TIMEOUTMS;
    }
    if (cfg->tries > 0U) {
        options.tries = (int) cfg->tries;
        mask |= ARES_OPT_TRIES;
    }
    if (cfg->servers != NULL) {
        /* The client's own servers: DNS only, not the hosts file. */
        options.lookups = (char *) "b";
        mask |= ARES_OPT_LOOKUPS;
    }
    status = ares_init_options(&r->channel, &options, mask);
    if (status == ARES_SUCCESS && cfg->servers != NULL) {
        status = ares_set_servers_ports_csv(r->channel, cfg->servers);
    }
    if (status != ARES_SUCCESS) {
        log_event("resolver.error", "\"step\":\"init\",\"status\":\"%s\"", ares_strerror(status));
        return -1;
    }
    return 0;
}

void resolver_start(resolver_t *r, const char *name)
{
    struct ares_addrinfo_hints hints;

    memset(&hints, 0, sizeof(hints));
    if (inet_pton(AF_INET, name, &r->address) == 1) {
        r->status = ARES_SUCCESS;
        r->state = RESOLVER_DONE;
        return;
    }
    hints.ai_family = AF_INET;
    r->state = RESOLVER_BUSY;
    /* The callback may run at once, inside this call. */
    ares_getaddrinfo(r->channel, name, NULL, &hints, on_addrinfo, r);
}

void resolver_cancel(resolver_t *r)
{
    if (r->state == RESOLVER_BUSY) {
        r->state = RESOLVER_IDLE;
        ares_cancel(r->channel);
    }
}

size_t resolver_poll_fds(const resolver_t *r, struct pollfd *out, size_t max)
{
    size_t n = 0;

    for (size_t i = 0; i < r->nfds && n < max; i++) {
        out[n].fd = r->fds[i].fd;
        out[n].events = r->fds[i].events;
        out[n].revents = 0;
        n++;
    }
    return n;
}

void resolver_process(resolver_t *r, const struct pollfd *fds, size_t n)
{
    ares_fd_events_t events[RESOLVER_MAX_FDS];
    size_t count = 0;

    for (size_t i = 0; i < n && count < RESOLVER_MAX_FDS; i++) {
        unsigned int e = 0;
        if ((fds[i].revents & (POLLIN | POLLERR | POLLHUP)) != 0) {
            e |= ARES_FD_EVENT_READ;
        }
        if ((fds[i].revents & POLLOUT) != 0) {
            e |= ARES_FD_EVENT_WRITE;
        }
        if (e != 0U) {
            events[count].fd = fds[i].fd;
            events[count].events = e;
            count++;
        }
    }
    /* With no events, it still runs the timeouts that are due. */
    (void) ares_process_fds(r->channel, count > 0U ? events : NULL, count, ARES_PROCESS_FLAG_NONE);
}

bool resolver_next_ms(const resolver_t *r, uint32_t now, uint32_t *at)
{
    struct timeval tv;

    if (r->channel == NULL || ares_timeout(r->channel, NULL, &tv) == NULL) {
        return false;
    }
    /* Rounded up, so the loop doesn't wake just before it is due. */
    *at = now + (uint32_t) tv.tv_sec * 1000U + ((uint32_t) tv.tv_usec + 999U) / 1000U;
    return true;
}

const char *resolver_error(int status)
{
    return ares_strerror(status);
}

void resolver_free(resolver_t *r)
{
    if (r->channel != NULL) {
        ares_destroy(r->channel);
        r->channel = NULL;
    }
    ares_library_cleanup();
}
