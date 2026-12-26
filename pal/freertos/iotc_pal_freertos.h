/*
 * The FreeRTOS PAL (architecture, section 7; api-design.md, section 17):
 * iotc_pal.h on FreeRTOS with FreeRTOS-Plus-TCP. One client per PAL: one
 * TCP socket, waited for with FreeRTOS_select(); a UDP socket that is
 * never bound, in the same set, for pal_wake() to signal; names looked up
 * with FreeRTOS_gethostbyname_a() (EVT-5). Plus-TCP's configuration needs
 * select, signals, callbacks and DNS callbacks
 * (boards/mps2-an386/FreeRTOSIPConfig.h).
 *
 * The server's host is an IPv4 address or a full name. Plus-TCP never asks
 * the DNS server for a name without a dot ("broker") or one that ends in
 * ".local": it keeps those for LLMNR and mDNS. With both off, as in that
 * configuration, it sends nothing, and the connection fails with the reason
 * resolve after the last try's timeout: 6 s by default.
 *
 *     static iotc_pal_t pal;
 *     iotc_pal_freertos_config_t pc = { .log_write = uart_write };
 *     // in a task, once Plus-TCP's network is up:
 *     if (iotc_pal_freertos_init(&pal, &pc) != IOTC_OK) ...
 *     iotc_init(&client, &cfg, &pal);
 *
 * The log is the compact record (LOG-3) on log_write, one line per call,
 * which tests/log's decoder turns into the Linux PAL's JSON lines.
 *
 * Entropy: the firmware gives iotc_pal_freertos_entropy(), its TRNG
 * (SEC-2). The PAL draws on it for pal_random(), Mbed TLS
 * (MBEDTLS_PSA_DRIVER_GET_ENTROPY) and Plus-TCP's random numbers.
 * test_entropy.c is one for QEMU, which has no TRNG: TEST ONLY.
 *
 * The store: LittleFS on the board's flash (iotc_flash.h,
 * iotc_store_lfs.h; api-design.md, section 24), mounted by init. A new
 * flash is formatted, and init logs store.formatted; one that can't be
 * mounted leaves the PAL without records, and init logs store.failed.
 */
#ifndef IOTC_PAL_FREERTOS_H
#define IOTC_PAL_FREERTOS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "FreeRTOS.h"
#include "semphr.h"
#include "FreeRTOS_IP.h"
#include "FreeRTOS_Sockets.h"

#include "iotc_pal.h"
#include "iotc_store_lfs.h"

typedef struct {
    /* Where the log goes: one whole line, with its line end, per call. It
     * either waits until the line is taken, as the reference firmware's
     * does, which holds the caller up on a slow UART; or puts it in a
     * buffer. A buffer that is full loses lines: count them, and say so,
     * as nothing else shows it. */
    void (*log_write)(const char *s, size_t len);
    /* The token's PKCS#11 library, linked in: its C_GetFunctionList(), or
     * NULL for none. */
    unsigned long (*pkcs11_get_function_list)(void **functions);
    const char *model;          /* pal_device_info()'s, or NULL */
    const char *firmware;       /* the firmware's version, or NULL */
    uint32_t dns_timeout_ms;    /* per try; 0: 2 s */
    uint32_t dns_tries;         /* 0: 3 */
    /* The flash for the store (CFG-6, RCN-14): the board's, or NULL for a
     * PAL without one. */
    const iotc_flash_t *flash;
} iotc_pal_freertos_config_t;

/* The PAL's state. Its fields are the PAL's own. */
struct iotc_pal {
    iotc_pal_freertos_config_t cfg;
    const char *boot_reason;    /* or NULL */
    SemaphoreHandle_t lock;     /* pal_lock() */
    SemaphoreHandle_t log_lock; /* a line at a time */
    SocketSet_t set;
    Socket_t wake;              /* in the set, for FreeRTOS_SignalSocket() */
    Socket_t sock;              /* the client's, or NULL */
    EventBits_t sock_bits;      /* what the set asks of it */
    bool connecting;
    Socket_t closing;           /* closed, still sending what was left */
    TickType_t closed_at;
    /* Name resolution: the lookup's callback runs in the IP task. */
    volatile uint8_t dns_state; /* resolver.c */
    volatile uint32_t dns_ip;   /* network order */
    const char *dns_host;       /* the caller's, while the lookup lasts */
    uint32_t dns_tries_left;
    /* The wall clock, once the firmware knows it. */
    bool time_known;
    int64_t time_base_s;
    uint32_t time_base_ms;
    /* The store, on cfg.flash: LittleFS, about 4 KB with its buffers. */
    iotc_store_lfs_t store;
};

/* From a task, once the network is up: IOTC_OK, or IOTC_E_INTERNAL when
 * FreeRTOS's heap can't hold the sockets or the mutexes. A store that
 * can't be mounted doesn't fail it. */
iotc_status_t iotc_pal_freertos_init(iotc_pal_t *p, const iotc_pal_freertos_config_t *cfg);
/* Close the sockets, at once, and free what init took. */
void iotc_pal_freertos_free(iotc_pal_t *p);

/* Whether a closed connection is still sending what was left: a firmware
 * that is about to stop waits for it, so the DISCONNECT goes out. */
bool iotc_pal_freertos_closing(iotc_pal_t *p);

/* The wall clock, as the firmware learns it (SNTP, a real-time clock):
 * pal_wall_time() counts on from it. Any task. */
void iotc_pal_freertos_set_time(iotc_pal_t *p, int64_t unix_s);

/* Why the device last started, for pal_device_info(): a reason of
 * api/schemas/sections/platform.schema.json, such as "reset", kept by
 * pointer; or NULL, the default, to leave it out. From the client's task,
 * before iotc_connect(). */
void iotc_pal_freertos_set_boot_reason(iotc_pal_t *p, const char *reason);

/* The firmware's entropy source: len random bytes into buf. true on
 * success. */
bool iotc_pal_freertos_entropy(uint8_t *buf, size_t len);

/* Within the PAL: the resolver (resolver.c) and the clock. */
void iotc_pal_freertos_dns_cancel(iotc_pal_t *p);
uint64_t iotc_pal_freertos_ms64(void);

#endif /* IOTC_PAL_FREERTOS_H */
