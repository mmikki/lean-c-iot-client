/*
 * lean-c-iot-client: the platform abstraction layer (PAL-2, PAL-3).
 * Architecture, section 7. One PAL per platform: pal/linux/, pal/freertos/.
 *
 * Every function takes the PAL's own state, so tests can use a fake PAL
 * (tests/unit/fake_pal.h) with a fake clock (EVT-7). Nothing here blocks,
 * except pal_wait() (EVT-2). Called from the client's task, except
 * pal_wake(), pal_lock() and pal_unlock(), which any task may call.
 */
#ifndef IOTC_PAL_H
#define IOTC_PAL_H

#include "iotc/iotc_json.h"
#include "iotc/iotc_types.h"
#include "iotc_log_ids.h"

/* Results of the socket and resolver functions, besides a count of bytes. */
enum {
    IOTC_PAL_WOULD_BLOCK = -1,  /* come back after the next wait */
    IOTC_PAL_PENDING = -2,      /* still resolving or connecting */
    IOTC_PAL_CLOSED = -3,       /* the peer closed the connection */
    IOTC_PAL_ERROR = -4
};

typedef struct {
    uint8_t family;             /* 4 or 6 */
    uint8_t addr[16];
} iotc_addr_t;

/* --- Name resolution, without blocking (EVT-5) ------------------------------ */

int pal_resolve_start(iotc_pal_t *p, const char *host);
/* 0 with *out set, IOTC_PAL_PENDING, or IOTC_PAL_ERROR. */
int pal_resolve_poll(iotc_pal_t *p, iotc_addr_t *out);

/* --- The client's one TCP connection ------------------------------------------ */

/* Start connecting: 0 or IOTC_PAL_ERROR. */
int pal_sock_connect(iotc_pal_t *p, const iotc_addr_t *a, uint16_t port);
/* 0 when connected, IOTC_PAL_PENDING, or IOTC_PAL_ERROR. */
int pal_sock_connect_poll(iotc_pal_t *p);
/* Bytes sent or received (> 0), IOTC_PAL_WOULD_BLOCK, IOTC_PAL_CLOSED or
 * IOTC_PAL_ERROR. Never blocks. */
int pal_sock_send(iotc_pal_t *p, const uint8_t *buf, size_t len);
int pal_sock_recv(iotc_pal_t *p, uint8_t *buf, size_t len);
/* Close, letting what was sent go out first, where the stack needs help
 * with that (architecture, section 7). */
void pal_sock_close(iotc_pal_t *p);

/* --- Time, waiting and waking --------------------------------------------------- */

/* A monotonic clock in milliseconds. It wraps after 49 days. */
uint32_t pal_now_ms(iotc_pal_t *p);

/* What pal_wait() waits for, besides the deadline and a wake-up. */
enum {
    IOTC_WAIT_READ = 1,         /* the socket is readable */
    IOTC_WAIT_WRITE = 2         /* the socket is writable, or connected */
};

/* The loop's only blocking call: returns when the socket is ready as asked,
 * the deadline is reached, or pal_wake() was called. */
void pal_wait(iotc_pal_t *p, uint32_t deadline_ms, unsigned int want);
/* Any task: make pal_wait() return. */
void pal_wake(iotc_pal_t *p);

/* Any task: the critical section around the command queue (API-2). */
void pal_lock(iotc_pal_t *p);
void pal_unlock(iotc_pal_t *p);

/* --- The token (ID-1; api-design.md, section 13, decision 1) ---------------------- */

/* The token's PKCS#11 library, as a CK_FUNCTION_LIST_PTR in *functions:
 * from module_path's C_GetFunctionList() on Linux (dlopen()), or the
 * library linked in, where there are no shared libraries; module_path is
 * then NULL. IOTC_OK, or IOTC_E_NOT_FOUND. The core calls
 * C_Initialize() and C_Finalize() itself. */
iotc_status_t pal_pkcs11(iotc_pal_t *p, const char *module_path, void **functions);

/* --- Randomness and wall-clock time ---------------------------------------------- */

/* Random bytes, for TLS and request IDs (REG-5). IOTC_E_INTERNAL on failure. */
iotc_status_t pal_random(iotc_pal_t *p, uint8_t *buf, size_t len);
/* Seconds since 1970, UTC. IOTC_E_NOT_FOUND while the platform doesn't
 * know the time (TLS-8, Q-8). */
iotc_status_t pal_wall_time(iotc_pal_t *p, int64_t *unix_s);

/* --- Logs (LOG-1) ---------------------------------------------------------------------- */

typedef enum {
    IOTC_LOG_ERROR,
    IOTC_LOG_WARN,
    IOTC_LOG_INFO,
    IOTC_LOG_DEBUG
} iotc_log_level_t;

typedef enum {
    IOTC_FIELD_U32,
    IOTC_FIELD_I32,
    IOTC_FIELD_STR,
    IOTC_FIELD_BOOL,
    IOTC_FIELD_NAME     /* u32, a value of the key's vocabulary: a state, a reason, ... */
} iotc_log_field_type_t;

typedef struct {
    uint8_t key;                    /* iotc_log_key_t */
    uint8_t type;                   /* iotc_log_field_type_t */
    union {
        uint32_t u32;
        int32_t i32;
        struct { const char *s; size_t len; } str;
        bool b;
    } v;
} iotc_log_field_t;

/* One event of the log contract (LOG-2, iotc_log_ids.h): its ID, which
 * holds its module, its level, and typed fields, all numbers but the rare
 * string such as a host name. Formatting is the PAL's job: JSON lines with
 * names on Linux (iotc_log_names.h), compact records on a UART
 * (iotc_log_compact.h). */
typedef struct {
    iotc_log_level_t level;
    uint16_t id;                    /* iotc_log_id_t */
    const iotc_log_field_t *fields;
    uint8_t n_fields;
} iotc_log_event_t;

void pal_log(iotc_pal_t *p, const iotc_log_event_t *e);

/* --- The device (REG-10) ------------------------------------------------------------- */

/* Write the members of the registration's platform section: model,
 * hardware, firmware, boot count and reason, as far as the platform knows
 * them (api/schemas/sections/platform.schema.json). Writes nothing if it
 * knows none. */
iotc_status_t pal_device_info(iotc_pal_t *p, iotc_json_writer_t *w);

/* Only for a product with the health report's module (HLT-2): write the
 * members of its platform part, as far as the platform knows them
 * (api/schemas/health.schema.json). Writes nothing if it knows none. */
iotc_status_t pal_health(iotc_pal_t *p, iotc_json_writer_t *w);

/* Only for a product with the health report's module (HLT-6): the TCP
 * segments with data that the client's connections have sent since the
 * start, and those sent again. IOTC_E_NOT_FOUND if the platform doesn't
 * know, as where the modem does TCP itself. */
iotc_status_t pal_segments(iotc_pal_t *p, uint32_t *sent, uint32_t *resent);

/* --- Storage (CFG-6), optional ------------------------------------------------------- */

/* Records the modules keep across a restart, named [a-z][a-z0-9_]{0,31}:
 * the simple configuration model's (src/cfg_simple), one for each
 * domain, named by the domain; configuration reconciliation's
 * (src/recon), named recon_*. The simple model checks each record it
 * reads, so for it a PAL needn't make writes atomic; configuration reconciliation needs them
 * atomic: after a power loss, a record is the old one or the new one,
 * never a mix. A PAL without storage gives IOTC_E_NOT_FOUND from each.
 * The Linux PAL keeps them as files (pal/linux/store.c); a PAL on a flash
 * without a file system can use the store on LittleFS
 * (iotc_store_lfs.h), as the FreeRTOS PAL does. */

/* Read the record named name into buf: IOTC_E_NOT_FOUND if there is none,
 * IOTC_E_TOO_LARGE if it doesn't fit cap. */
iotc_status_t pal_store_read(iotc_pal_t *p, const char *name, uint8_t *buf, size_t cap, size_t *len);

/* Read up to len bytes of the record named name from offset into buf, and
 * in *got how many: fewer at its end, none past it. IOTC_E_NOT_FOUND if
 * there is none. For a record's header without its content. */
iotc_status_t pal_store_read_at(iotc_pal_t *p, const char *name, size_t offset, uint8_t *buf, size_t len,
                                size_t *got);

/* Replace the record named name with the parts, one after the other. May
 * block for as long as the medium takes. A write that fails leaves the old
 * record; the store on LittleFS says IOTC_E_FULL when it has no room. */
iotc_status_t pal_store_write(iotc_pal_t *p, const char *name, const iotc_blob_t *parts, size_t n);

/* Remove the record named name, if there is one. */
void pal_store_erase(iotc_pal_t *p, const char *name);

#endif /* IOTC_PAL_H */
