/*
 * The Linux PAL's name resolution (EVT-5, D-13): c-ares inside the loop,
 * without a thread. Its sockets join pal_wait()'s poll() set, and its
 * timeouts the wait's deadline; the answer arrives in a callback while
 * pal_wait() hands c-ares what poll() saw. From the spike's resolver.c.
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>

#include <ares.h>

#include "resolver.h"

enum { IDLE, BUSY, DONE, FAILED };

/* c-ares says which sockets it wants watched, and for what. */
static void on_sock_state(void *data, ares_socket_t fd, int readable, int writable)
{
    iotc_pal_t *p = data;
    unsigned int i;
    short events = (short)((readable != 0 ? POLLIN : 0) | (writable != 0 ? POLLOUT : 0));

    for (i = 0; i < p->n_dns_fds && p->dns_fds[i].fd != fd; i++) {
    }
    if (events == 0) {
        if (i < p->n_dns_fds) {
            p->dns_fds[i] = p->dns_fds[--p->n_dns_fds];
        }
        return;
    }
    if (i == p->n_dns_fds) {
        if (p->n_dns_fds == IOTC_PAL_DNS_FDS) {
            return;   /* c-ares times the query out */
        }
        p->n_dns_fds++;
    }
    p->dns_fds[i].fd = fd;
    p->dns_fds[i].events = events;
}

static bool to_addr(const struct sockaddr *sa, iotc_addr_t *out)
{
    memset(out, 0, sizeof(*out));
    if (sa->sa_family == AF_INET) {
        struct sockaddr_in in;

        memcpy(&in, sa, sizeof(in));
        out->family = 4;
        memcpy(out->addr, &in.sin_addr, 4);
        return true;
    }
    if (sa->sa_family == AF_INET6) {
        struct sockaddr_in6 in6;

        memcpy(&in6, sa, sizeof(in6));
        out->family = 6;
        memcpy(out->addr, &in6.sin6_addr, 16);
        return true;
    }
    return false;
}

/* The answer: its first IPv4 address, or else its first IPv6 one. */
static void on_addrinfo(void *arg, int status, int timeouts, struct ares_addrinfo *res)
{
    iotc_pal_t *p = arg;
    const struct ares_addrinfo_node *v6 = NULL;

    (void)timeouts;
    if (p->dns_state != BUSY || status == ARES_ECANCELLED || status == ARES_EDESTRUCTION) {
        ares_freeaddrinfo(res);
        return;
    }
    p->dns_state = FAILED;
    for (const struct ares_addrinfo_node *n = res != NULL ? res->nodes : NULL; n != NULL; n = n->ai_next) {
        if (n->ai_family == AF_INET && to_addr(n->ai_addr, &p->dns_addr)) {
            p->dns_state = DONE;
            break;
        }
        if (n->ai_family == AF_INET6 && v6 == NULL) {
            v6 = n;
        }
    }
    if (p->dns_state == FAILED && v6 != NULL && to_addr(v6->ai_addr, &p->dns_addr)) {
        p->dns_state = DONE;
    }
    ares_freeaddrinfo(res);
}

iotc_status_t iotc_pal_dns_init(iotc_pal_t *p)
{
    struct ares_options o;
    int mask = ARES_OPT_SOCK_STATE_CB;
    int status = ares_library_init(ARES_LIB_INIT_ALL);

    memset(&o, 0, sizeof(o));
    o.sock_state_cb = on_sock_state;
    o.sock_state_cb_data = p;
    if (p->cfg.dns_timeout_ms > 0U) {
        o.timeout = (int)p->cfg.dns_timeout_ms;
        mask |= ARES_OPT_TIMEOUTMS;
    }
    if (p->cfg.dns_tries > 0U) {
        o.tries = (int)p->cfg.dns_tries;
        mask |= ARES_OPT_TRIES;
    }
    if (p->cfg.dns_servers != NULL) {
        static char dns_only[] = "b";   /* the client's own servers: DNS, not the hosts file */

        o.lookups = dns_only;
        mask |= ARES_OPT_LOOKUPS;
    }
    if (status == ARES_SUCCESS) {
        status = ares_init_options(&p->dns, &o, mask);
    }
    if (status == ARES_SUCCESS && p->cfg.dns_servers != NULL) {
        status = ares_set_servers_ports_csv(p->dns, p->cfg.dns_servers);
    }
    if (status != ARES_SUCCESS) {
        (void)fprintf(stderr, "iotc_pal_linux: c-ares: %s\n", ares_strerror(status));
        return IOTC_E_INTERNAL;
    }
    return IOTC_OK;
}

void iotc_pal_dns_free(iotc_pal_t *p)
{
    if (p->dns != NULL) {
        ares_destroy(p->dns);
        p->dns = NULL;
        ares_library_cleanup();
    }
}

int pal_resolve_start(iotc_pal_t *p, const char *host)
{
    struct ares_addrinfo_hints hints;

    if (p->dns_state == BUSY) {
        p->dns_state = IDLE;
        ares_cancel(p->dns);
    }
    memset(&p->dns_addr, 0, sizeof(p->dns_addr));
    if (p->proxy.host[0] != '\0') {
        p->proxy.target = host;   /* the proxy resolves it (CONN-8) */
        host = p->proxy.host;
    }
    if (inet_pton(AF_INET, host, p->dns_addr.addr) == 1) {
        p->dns_addr.family = 4;
        p->dns_state = DONE;
        return 0;
    }
    if (inet_pton(AF_INET6, host, p->dns_addr.addr) == 1) {
        p->dns_addr.family = 6;
        p->dns_state = DONE;
        return 0;
    }
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    p->dns_state = BUSY;
    ares_getaddrinfo(p->dns, host, NULL, &hints, on_addrinfo, p);   /* may answer at once */
    return 0;
}

int pal_resolve_poll(iotc_pal_t *p, iotc_addr_t *out)
{
    switch (p->dns_state) {
    case DONE:
        *out = p->dns_addr;
        p->dns_state = IDLE;
        return 0;
    case BUSY:
        return IOTC_PAL_PENDING;
    default:
        p->dns_state = IDLE;
        return IOTC_PAL_ERROR;
    }
}

unsigned int iotc_pal_dns_fds(const iotc_pal_t *p, struct pollfd *out)
{
    for (unsigned int i = 0; i < p->n_dns_fds; i++) {
        out[i].fd = p->dns_fds[i].fd;
        out[i].events = p->dns_fds[i].events;
        out[i].revents = 0;
    }
    return p->dns_state == BUSY ? p->n_dns_fds : 0U;
}

int iotc_pal_dns_timeout(const iotc_pal_t *p, int ms)
{
    struct timeval max = { ms / 1000, (long)(ms % 1000) * 1000L };
    struct timeval tv;

    if (p->dns_state != BUSY || ares_timeout(p->dns, &max, &tv) == NULL) {
        return ms;
    }
    return (int)(tv.tv_sec * 1000 + (tv.tv_usec + 999) / 1000);   /* rounded up: never wake just before */
}

void iotc_pal_dns_process(iotc_pal_t *p, const struct pollfd *fds, unsigned int n)
{
    ares_fd_events_t events[IOTC_PAL_DNS_FDS];
    size_t count = 0;

    if (p->dns_state != BUSY) {
        return;
    }
    for (unsigned int i = 0; i < n && count < IOTC_PAL_DNS_FDS; i++) {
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
    /* With no events it still runs the timeouts that are due. */
    (void)ares_process_fds(p->dns, count > 0U ? events : NULL, count, ARES_PROCESS_FLAG_NONE);
}
