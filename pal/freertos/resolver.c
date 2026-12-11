/*
 * The FreeRTOS PAL's name resolution (EVT-5): FreeRTOS_gethostbyname_a()
 * sends the query and returns; Plus-TCP's IP task calls on_answer() with
 * the answer, or with none when the try times out, and that wakes the
 * loop. IPv4 only, as the PAL (FreeRTOSIPConfig.h). The DNS server is the
 * network endpoint's.
 *
 * The PAL tries again itself, dns_tries times in all, as c-ares does for
 * the Linux PAL: Plus-TCP's lookup with a callback sends one query, and
 * loses the answer if it comes before the query's socket is closed
 * (docs/upstream-issues.md, UP-11). A name the server doesn't know gets
 * no callback, so it fails after the last try's timeout.
 *
 * Sending the query waits only if the stack has no network buffer free:
 * at most ipconfigDNS_SEND_BLOCK_TIME_TICKS, 500 ms by default.
 */
#include <string.h>

#include "FreeRTOS_DNS.h"

#include "iotc_pal_freertos.h"

enum { DNS_IDLE, DNS_BUSY, DNS_AGAIN, DNS_DONE, DNS_FAILED };

#define DNS_TIMEOUT_MS 2000U
#define DNS_TRIES 3U

/* From the IP task, which has a higher priority than the client's: the
 * loop never sees half of it. */
static void on_answer(const char *name, void *search_id, struct freertos_addrinfo *info)
{
    iotc_pal_t *p = search_id;

    (void)name;
    if (p->dns_state != DNS_BUSY) {
        return;
    }
    if (info != NULL && info->ai_family == FREERTOS_AF_INET4 && info->ai_addr != NULL) {
        p->dns_ip = info->ai_addr->sin_address.ulIP_IPv4;
        p->dns_state = DNS_DONE;
    } else {
        /* Timed out. Not from here: a query sends to the IP task. */
        p->dns_state = p->dns_tries_left > 0U ? DNS_AGAIN : DNS_FAILED;
    }
    pal_wake(p);
}

static void ask(iotc_pal_t *p)
{
    uint32_t ip;

    p->dns_tries_left--;
    p->dns_state = DNS_BUSY;
    ip = FreeRTOS_gethostbyname_a(p->dns_host, on_answer, p,
                                  p->cfg.dns_timeout_ms != 0U ? p->cfg.dns_timeout_ms : DNS_TIMEOUT_MS);
    if (ip != 0U && p->dns_state == DNS_BUSY) {   /* known at once */
        p->dns_ip = ip;
        p->dns_state = DNS_DONE;
    }
}

void iotc_pal_freertos_dns_cancel(iotc_pal_t *p)
{
    if (p->dns_state == DNS_BUSY) {
        FreeRTOS_gethostbyname_cancel(p);
    }
    p->dns_state = DNS_IDLE;
}

int pal_resolve_start(iotc_pal_t *p, const char *host)
{
    uint32_t ip = 0;

    iotc_pal_freertos_dns_cancel(p);
    if (strchr(host, ':') != NULL) {
        return IOTC_PAL_ERROR;   /* an IPv6 address */
    }
    if (FreeRTOS_inet_pton4(host, &ip) == pdPASS) {
        p->dns_ip = ip;
        p->dns_state = DNS_DONE;
        return 0;
    }
    p->dns_host = host;
    p->dns_tries_left = p->cfg.dns_tries != 0U ? p->cfg.dns_tries : DNS_TRIES;
    ask(p);
    return 0;
}

int pal_resolve_poll(iotc_pal_t *p, iotc_addr_t *out)
{
    uint32_t ip;

    if (p->dns_state == DNS_AGAIN) {
        ask(p);
        if (p->dns_state != DNS_DONE) {
            return IOTC_PAL_PENDING;
        }
    }
    if (p->dns_state == DNS_BUSY) {
        return IOTC_PAL_PENDING;
    }
    if (p->dns_state != DNS_DONE) {
        return IOTC_PAL_ERROR;
    }
    ip = p->dns_ip;
    memset(out, 0, sizeof(*out));
    out->family = 4;
    memcpy(out->addr, &ip, 4);   /* network order: the address's bytes */
    return 0;
}
