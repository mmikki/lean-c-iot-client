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
 * which tiny-test-harness reads as the device's structured log. A line
 * waits for a slow reader. One that the descriptor refuses, such as a full
 * pipe set not to wait, is lost, and iotc_pal_linux_log_lost() counts it.
 */
#ifndef IOTC_PAL_LINUX_H
#define IOTC_PAL_LINUX_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#include "iotc_pal.h"

#define IOTC_PAL_DNS_FDS 4      /* c-ares's sockets watched at once */
#define IOTC_PAL_PROXY_BUF 768  /* the CONNECT request, then the proxy's reply header */

typedef struct {
    const char *dns_servers;    /* "ip:port,...": the client's own DNS servers, DNS only; NULL: the system's */
    uint32_t dns_timeout_ms;    /* per try; 0: c-ares's default */
    uint32_t dns_tries;         /* 0: c-ares's default */
    const char *model;          /* pal_device_info()'s model, or NULL */
    int log_fd;                 /* where the log goes: 0 means stderr */
    /* An HTTP CONNECT proxy (CONN-8): "host:port", "[v6]:port", or NULL
     * for none. The PAL resolves and connects to the proxy, and asks it
     * for a tunnel to the client's host and port, which the proxy
     * resolves. TLS then runs through the tunnel, end to end. */
    const char *proxy;
    /* "user:password" for the proxy's Basic authentication, or NULL.
     * A secret: never logged (LOG-4). */
    const char *proxy_auth;
    /* Where the PAL keeps the configuration domains across a restart
     * (CFG-6): a directory, one file for each domain. NULL: no storage. */
    const char *state_dir;
} iotc_pal_linux_config_t;

/* The PAL's state. Its fields are the PAL's own. */
struct iotc_pal {
    iotc_pal_linux_config_t cfg;
    const char *boot_reason;    /* or NULL */
    pthread_mutex_t lock;
    int wake_fd;                /* an eventfd: pal_wake() */
    uint32_t log_lost;          /* iotc_pal_linux_log_lost()'s; atomic */
    int sock;                   /* the client's socket, or -1 */
    bool segments_known;        /* pal_segments()'s, of the sockets closed so far */
    uint32_t segments_sent;
    uint32_t segments_resent;
    int watch_fd;               /* iotc_pal_linux_watch()'s, or -1 */
    unsigned int watch_want;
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
    /* The HTTP CONNECT proxy (CONN-8). */
    struct {
        char host[256];         /* empty: no proxy */
        uint16_t port;
        const char *target;     /* the client's host, as pal_resolve_start() got it */
        uint16_t target_port;
        int phase;              /* proxy.c */
        size_t len;             /* in buf: the request, then the reply */
        size_t sent;
        char buf[IOTC_PAL_PROXY_BUF];
    } proxy;
};

/* IOTC_OK; IOTC_E_ARG for a proxy that can't work, or IOTC_E_INTERNAL;
 * the reason on stderr. */
iotc_status_t iotc_pal_linux_init(iotc_pal_t *p, const iotc_pal_linux_config_t *cfg);
void iotc_pal_linux_free(iotc_pal_t *p);

/* How many log lines weren't written whole, since iotc_pal_linux_init().
 * From any thread. */
uint32_t iotc_pal_linux_log_lost(const iotc_pal_t *p);

/* The client's task: one more descriptor for pal_wait() to watch, so that
 * the wait ends when it is ready, as for the client's socket. want is
 * IOTC_WAIT_READ and IOTC_WAIT_WRITE; 0, or fd -1, watches nothing. Kept
 * until the next call. For a module's own socket, such as the forwarder's
 * local leg (api-design.md, section 18.3); the module reads and writes it
 * itself, without blocking, in its on_step. */
void iotc_pal_linux_watch(iotc_pal_t *p, int fd, unsigned int want);

/* Why the device last started, for pal_device_info(): a reason of
 * api/schemas/sections/platform.schema.json, such as "reset", kept by
 * pointer; or NULL, the default, to leave it out. From the client's
 * thread, before iotc_connect(). */
void iotc_pal_linux_set_boot_reason(iotc_pal_t *p, const char *reason);

#endif /* IOTC_PAL_LINUX_H */
