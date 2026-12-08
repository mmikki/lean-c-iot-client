/*
 * The Linux PAL (architecture, section 7): iotc_pal.h on Linux, for a
 * device or a container. One client per PAL: one socket, waited for with
 * poll(), with c-ares's sockets for name resolution (EVT-5, D-13) and an
 * eventfd for pal_wake().
 *
 *     static iotc_pal_t pal;
 *     iotc_pal_linux_config_t pc = { 0 };
 *     if (iotc_pal_linux_init(&pal, &pc) != IOTC_OK) ...
 *     iotc_init(&client, &cfg, &pal);
 *
 * The log is JSON lines on stderr, with the contract's names
 * (docs/log-events.md), as scripts/log_decode.py prints a compact record:
 *
 *     {"level":"info","module":"core","event":"conn.state","state":"connected","reason":"none"}
 *
 * which tiny-test-harness reads as the device's structured log.
 */
#ifndef IOTC_PAL_LINUX_H
#define IOTC_PAL_LINUX_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#include "iotc_pal.h"

#define IOTC_PAL_DNS_FDS 4      /* c-ares's sockets watched at once */

typedef struct {
    const char *dns_servers;    /* "ip:port,...": the client's own DNS servers, DNS only; NULL: the system's */
    uint32_t dns_timeout_ms;    /* per try; 0: c-ares's default */
    uint32_t dns_tries;         /* 0: c-ares's default */
    const char *model;          /* pal_device_info()'s model, or NULL */
    int log_fd;                 /* where the log goes: 0 means stderr */
} iotc_pal_linux_config_t;

/* The PAL's state. Its fields are the PAL's own. */
struct iotc_pal {
    iotc_pal_linux_config_t cfg;
    pthread_mutex_t lock;
    int wake_fd;                /* an eventfd: pal_wake() */
    int sock;                   /* the client's socket, or -1 */
    void *pkcs11;               /* the token's library, from dlopen() */
    /* Name resolution. */
    struct ares_channeldata *dns;
    int dns_state;              /* 0 idle, 1 busy, 2 done, 3 failed */
    iotc_addr_t dns_addr;
    struct {
        int fd;
        short events;
    } dns_fds[IOTC_PAL_DNS_FDS];
    unsigned int n_dns_fds;
};

/* IOTC_OK, or IOTC_E_INTERNAL with the reason on stderr. */
iotc_status_t iotc_pal_linux_init(iotc_pal_t *p, const iotc_pal_linux_config_t *cfg);
void iotc_pal_linux_free(iotc_pal_t *p);

#endif /* IOTC_PAL_LINUX_H */
