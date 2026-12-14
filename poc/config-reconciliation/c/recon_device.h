/* The device's side of configuration reconciliation: a C spike of the
 * PoC's device.py (docs/config-reconciliation.md). Transport-agnostic: a
 * message comes in and goes out as its type, the topic's last part, and
 * its CBOR payload. No allocation: everything is in recon_device_t, whose
 * size the build's limits set (recon_config.h). Not thread-safe. */
#ifndef RECON_DEVICE_H
#define RECON_DEVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "recon_config.h"

/* The message types: the topic's last part, cfg/<type>. */
typedef enum {
    RECON_STATE,        /* d2c: the device's state report */
    RECON_STATE_ACK,    /* c2d: the report is stored */
    RECON_AUDIT,        /* d2c: audit events */
    RECON_AUDIT_ACK,    /* c2d: the events up to a number are stored */
    RECON_CHANGE,       /* c2d: a change, or a rebase */
    RECON_FETCH,        /* c2d: a request for a content */
    RECON_CONTENT,      /* d2c: the content asked for */
} recon_type_t;

/* A local edit's result, and the verifier's answers. */
typedef enum {
    RECON_OK,
    RECON_E_NOT_ALLOWED,    /* a device without local edits */
    RECON_E_CLOCK,          /* the clock went back past the last time trusted */
    RECON_E_DOMAIN,         /* no such domain, or the licence doesn't list it */
    RECON_E_SIGNATURE,      /* the licence isn't the licensing server's */
    RECON_E_DEVICE,         /* the licence is for another device */
    RECON_E_EXPIRED,
    RECON_E_LICENCE_ID,     /* longer than the audit keeps */
    RECON_E_INVALID,        /* not deterministic CBOR, too large, or not valid in its schema */
    RECON_E_FULL,           /* no room for another domain */
} recon_result_t;

/* What the device asks of its platform and its application. */
typedef struct {
    void *ctx;
    /* SHA-256 of data, its first RECON_HASH_BYTES bytes. */
    void (*hash)(void *ctx, const uint8_t *data, size_t len, uint8_t *out);
    /* Is the content, deterministic CBOR already, valid in the domain's
     * schema? The empty map is valid in every schema (2.4). */
    bool (*valid)(void *ctx, const char *domain, uint32_t schema, const uint8_t *content, size_t len);
    /* A firmware update's conversion of a content from one schema to a
     * later one: its length in out, or -1. */
    long (*convert)(void *ctx, const char *domain, uint32_t from, uint32_t to,
                    const uint8_t *in, size_t len, uint8_t *out, size_t cap);
    /* The integrator's licence verifier (2.8): RECON_OK and the licence
     * ID's length in *id_len, its first cap bytes in id; or why not. */
    recon_result_t (*verify)(void *ctx, const uint8_t *licence, size_t len, const char *serial,
                             const char *domain, uint64_t now, uint8_t *id, size_t cap, size_t *id_len);
    /* A message to send, at QoS 0, on d2c/{serial}/cfg/<type>. */
    void (*send)(void *ctx, recon_type_t type, const uint8_t *payload, size_t len);
    /* A part of what survives a restart changed: write it to storage,
     * atomically (2.5). index is the domain's for RECON_KEEP_DOMAIN. */
    void (*keep)(void *ctx, int what, int index);
} recon_hooks_t;

#define RECON_KEEP_DOMAIN 0
#define RECON_KEEP_AUDIT 1
#define RECON_KEEP_COUNTS 2

/* A domain's record in storage. */
typedef struct {
    char name[RECON_NAME_BYTES + 1];
    uint8_t name_len;
    bool has_from;              /* converted by a firmware update, not yet reported as applied */
    uint16_t len;
    uint32_t schema;
    uint32_t n;                 /* the last change from the cloud applied */
    uint32_t e;                 /* local edits since */
    uint32_t from_schema;
    uint8_t from_hash[RECON_HASH_BYTES];
    uint8_t content[RECON_DOMAIN_BYTES];
} recon_domain_t;

#if RECON_AUDIT_EVENTS
typedef struct {
    uint32_t seq;
    uint32_t schema;
    uint32_t n;
    uint32_t e;
    uint64_t at;
    int32_t reason;             /* -1: none */
    uint8_t domain;             /* its index */
    uint8_t licence_len;
    uint8_t before[RECON_HASH_BYTES];
    uint8_t after[RECON_HASH_BYTES];
    uint8_t licence[RECON_LICENCE_ID_BYTES];
} recon_event_t;
#endif

/* What survives a restart. */
typedef struct {
    recon_domain_t domains[RECON_MAX_DOMAINS];   /* in the order of their names' CBOR encodings */
    /* Reports are numbered block * 65536 + count: the block here, a new
     * one at each start and when the count runs out, the count in RAM.
     * Numbers rise across restarts; storage is written once a start. */
    uint32_t report_block;
    uint8_t count;
#if RECON_LOCAL_EDITS
    uint64_t trusted_time;
#endif
#if RECON_AUDIT_EVENTS
    recon_event_t audit[RECON_AUDIT_EVENTS];     /* a ring, oldest first */
    uint16_t audit_first;
    uint16_t audit_count;
    uint32_t next_seq;
    uint32_t lost;
#endif
} recon_store_t;

typedef struct {
    recon_store_t store;
    /* RAM only. */
    const recon_hooks_t *hooks;
    const char *serial;
    bool online;
    uint8_t hash[RECON_MAX_DOMAINS][RECON_HASH_BYTES];   /* each content's */
    /* The report each domain was last sent in, until acknowledged; 0 once
     * it is. A full report waiting is resent full. No copies: a resend
     * carries what the domains have now (2.3). */
    uint64_t sent[RECON_MAX_DOMAINS];
    uint64_t full;
    uint32_t count;              /* the reports in this block */
    uint8_t buf[RECON_MAX_PACKET];   /* the message being written */
} recon_device_t;

/* A new device, with an empty store; or, with keep true, one restarting
 * from the store it had, which takes a new block of report numbers. */
void recon_init(recon_device_t *dev, const recon_hooks_t *hooks, const char *serial, bool keep);

/* Manufacture, or a firmware update that brings a domain: its first
 * content, n and e at 0. */
recon_result_t recon_add_domain(recon_device_t *dev, const char *name, uint32_t schema,
                                const uint8_t *content, size_t len);
/* A firmware update that moves a domain to a later schema. */
recon_result_t recon_update_schema(recon_device_t *dev, const char *name, uint32_t schema);

void recon_connect(recon_device_t *dev);
void recon_disconnect(recon_device_t *dev);
/* The resend timer: true if something went again. */
bool recon_resend(recon_device_t *dev);
/* A message from the cloud, on c2d/{serial}/cfg/<type>. */
void recon_receive(recon_device_t *dev, recon_type_t type, const uint8_t *payload, size_t len);

/* A technician's edit, with a licence; reason is the tool's, or -1. */
recon_result_t recon_local_edit(recon_device_t *dev, const char *domain, const uint8_t *content, size_t len,
                                const uint8_t *licence, size_t licence_len, uint64_t now, int32_t reason);

#endif
