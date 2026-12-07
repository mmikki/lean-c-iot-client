/*
 * Spike on FreeRTOS: resolver.h with IPv4 addresses only. A name fails at
 * once. Looking names up without blocking needs FreeRTOS-Plus-TCP's
 * FreeRTOS_gethostbyname_a() (ipconfigDNS_USE_CALLBACKS), which this build
 * doesn't measure yet.
 */
#include "resolver.h"

#include <arpa/inet.h>
#include <string.h>

#define STATUS_NAMES_UNSUPPORTED 1

int resolver_init(resolver_t *r, const resolver_config_t *cfg)
{
    (void) cfg;
    memset(r, 0, sizeof(*r));
    return 0;
}

void resolver_start(resolver_t *r, const char *name)
{
    if (inet_pton(AF_INET, name, &r->address) == 1) {
        r->status = 0;
        r->state = RESOLVER_DONE;
    } else {
        r->status = STATUS_NAMES_UNSUPPORTED;
        r->state = RESOLVER_FAILED;
    }
}

void resolver_cancel(resolver_t *r)
{
    r->state = RESOLVER_IDLE;
}

size_t resolver_poll_fds(const resolver_t *r, struct pollfd *out, size_t max)
{
    (void) r;
    (void) out;
    (void) max;
    return 0;
}

void resolver_process(resolver_t *r, const struct pollfd *fds, size_t n)
{
    (void) r;
    (void) fds;
    (void) n;
}

bool resolver_next_ms(const resolver_t *r, uint32_t now, uint32_t *at)
{
    (void) r;
    (void) now;
    (void) at;
    return false;
}

const char *resolver_error(int status)
{
    return status == STATUS_NAMES_UNSUPPORTED ? "names are not looked up in this build" : "unknown";
}

void resolver_free(resolver_t *r)
{
    (void) r;
}

void resolver_heap(size_t *now, size_t *peak, size_t *allocs)
{
    *now = *peak = *allocs = 0;
}

size_t resolver_heap_largest(void)
{
    return 0;
}
