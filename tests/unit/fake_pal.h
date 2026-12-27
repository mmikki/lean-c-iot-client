/*
 * A fake PAL for unit tests (TEST-1, EVT-7): a clock the test sets, a
 * scripted resolver and socket, a counter of wake-ups, a log that keeps
 * events, and random bytes from a counter. Nothing touches the OS.
 */
#ifndef FAKE_PAL_H
#define FAKE_PAL_H

#include "iotc_pal.h"

#define FAKE_PAL_BUF 4096
#define FAKE_PAL_LOG 64
#define FAKE_PAL_LOG_FIELDS 12
#define FAKE_PAL_LOG_STR 48
#define FAKE_PAL_RECORDS 64   /* configuration reconciliation keeps many: counters, domains, events */
#define FAKE_PAL_RECORD 1100

/* The PAL's storage (CFG-6): records by name. A test copies it across a
 * restart, as a device's flash survives one. */
typedef struct {
    bool none;                  /* no storage: IOTC_E_NOT_FOUND */
    iotc_status_t write_fails;  /* if not IOTC_OK, what each write returns */
    unsigned int fail_at;       /* if not 0, this write fails alone, counted as writes counts */
    unsigned int writes, erases;
    struct {
        char name[40];
        uint8_t data[FAKE_PAL_RECORD];
        size_t len;
    } records[FAKE_PAL_RECORDS];
} fake_store_t;

/* A logged event, with copies of its fields: the caller's live only during
 * pal_log(). A string longer than FAKE_PAL_LOG_STR - 1 is cut. */
typedef struct {
    iotc_log_event_t e;
    iotc_log_field_t fields[FAKE_PAL_LOG_FIELDS];
    char strs[FAKE_PAL_LOG_FIELDS][FAKE_PAL_LOG_STR];
} fake_pal_log_t;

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
    size_t recv_room;           /* 0: unlimited; else the most one recv returns */
    void (*on_recv)(void);      /* if set, each recv calls it, and fails */
    uint32_t recv_cost_ms;      /* how far each recv that returns bytes moves the clock */
    uint8_t tx[FAKE_PAL_BUF];
    size_t tx_len;
    size_t send_room;           /* 0: unlimited */
    /* The server has closed: each send gives IOTC_PAL_CLOSED. Its bytes go
     * to tx all the same, for a test whose server is yet to say why. */
    bool send_closed;
    bool send_blocked;          /* the socket takes nothing: IOTC_PAL_WOULD_BLOCK */
    bool closed;

    /* pal_wait(): the last call, and how far it moves the clock. */
    uint32_t waited_until;
    unsigned int waited_want;

    uint8_t next_random;
    uint8_t random[16];         /* given first, then next_random's counter */
    uint8_t random_len, random_pos;
    bool random_fails;
    void (*on_random)(void);    /* called in each pal_random(), if set */
    bool wall_time_known;
    bool segments_known;        /* pal_segments() */
    uint32_t segments_sent, segments_resent;
    int64_t wall_time;

    fake_pal_log_t log[FAKE_PAL_LOG];
    unsigned int n_log;
    unsigned int pkcs11_loads;  /* pal_pkcs11()'s calls that loaded a library */

    const char *model;          /* pal_device_info(): NULL writes nothing */
    iotc_status_t (*device_info)(iotc_json_writer_t *w);   /* if set, writes in model's place */
    iotc_status_t (*health)(iotc_json_writer_t *w);        /* pal_health(): NULL writes nothing */
    void *(*pkcs11_wrap)(void *functions);   /* if set, pal_pkcs11() gives its list (p11_watch.h) */
    fake_store_t store;
};

void fake_pal_init(iotc_pal_t *p);
/* Bytes the "server" sends next. */
void fake_pal_server_sends(iotc_pal_t *p, const void *data, size_t len);
/* The index of the first logged event with this name, or -1. */
int fake_pal_find_log(const iotc_pal_t *p, const char *event);
/* The index of the first event with this name at or after index from, or -1. */
int fake_pal_find_log_from(const iotc_pal_t *p, const char *event, int from);
/* A field of logged event i, or NULL. */
const iotc_log_field_t *fake_pal_log_field(const iotc_pal_t *p, int i, const char *key);
/* A string field of logged event i, or the name of a named one (a state,
 * a reason, ...), or "" if it has neither. */
const char *fake_pal_log_str(const iotc_pal_t *p, int i, const char *key);
/* The record named name, or NULL. */
const uint8_t *fake_pal_record(const iotc_pal_t *p, const char *name, size_t *len);
/* Put a record in the store as it is, as a test's damaged one. */
void fake_pal_put_record(iotc_pal_t *p, const char *name, const void *data, size_t len);

#endif /* FAKE_PAL_H */
