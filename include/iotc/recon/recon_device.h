/* The device's side of configuration reconciliation: a C spike of the
 * PoC's device.py (docs/config-reconciliation.md). Transport-agnostic: a
 * message comes in and goes out as its type, the topic's last part, and
 * its CBOR payload. No allocation: RAM is recon_device_t, whose size the
 * build's limits set (recon_config.h), and what survives a restart is in
 * the platform's storage, as records. Not thread-safe. */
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

/* A result, and the verifier's answers. */
typedef enum {
    RECON_OK,
    RECON_E_NOT_ALLOWED,    /* a device without local edits */
    RECON_E_CLOCK,          /* the clock went back past the last time trusted */
    RECON_E_DOMAIN,         /* no such domain, or the licence doesn't list it */
    RECON_E_SIGNATURE,      /* the licence isn't the licensing server's */
    RECON_E_DEVICE,         /* the licence is for another device */
    RECON_E_EXPIRED,
    RECON_E_LICENCE_ID,     /* longer than the audit keeps, or not UTF-8 text */
    RECON_E_INVALID,        /* not deterministic CBOR, too large, or not valid in its schema */
    RECON_E_FULL,           /* no room for another domain */
    RECON_E_STORAGE,        /* storage refused a write: nothing changed */
} recon_result_t;

/* The records in storage, by number. Each record's fixed part holds a
 * CRC-32 over the record as written, its content too, with the CRC's own
 * field 0 while it is computed. A record whose CRC, format or fields don't
 * hold is damaged, and the device treats it as missing (RCN-14). */
#define RECON_ID_COUNTS 0u                                /* the counters */
#define RECON_ID_DOMAIN(slot) (1u + (uint32_t)(slot))     /* a domain: its header, then its content */
#define RECON_ID_EVENT(seq) (1u + RECON_MAX_DOMAINS + (uint32_t)((seq) % (RECON_AUDIT_EVENTS ? RECON_AUDIT_EVENTS : 1)))
/* A domain's content before a change on trial (step 19): its trial's header,
 * then the content. */
#define RECON_ID_TRIAL(slot) \
    (1u + RECON_MAX_DOMAINS + (RECON_AUDIT_EVENTS ? RECON_AUDIT_EVENTS : 1u) + (uint32_t)(slot))
/* Every record's id is below it. */
#define RECON_RECORDS RECON_ID_TRIAL(RECON_MAX_DOMAINS)

/* What the device asks of its platform and its application. */
typedef struct {
    void *ctx;
    /* SHA-256 of data, its first RECON_HASH_BYTES bytes. */
    void (*hash)(void *ctx, const uint8_t *data, size_t len, uint8_t *out);
    /* Is the content, deterministic CBOR already, valid in the domain's
     * schema? The empty map is valid in every schema (2.4). */
    bool (*valid)(void *ctx, const char *domain, uint32_t schema, const uint8_t *content, size_t len);
    /* The integrator's licence verifier (2.8): RECON_OK and the licence
     * ID's length in *id_len, its first cap bytes in id; or why not. The
     * ID is UTF-8 text, which the audit sends: the device refuses any
     * other with RECON_E_LICENCE_ID. */
    recon_result_t (*verify)(void *ctx, const uint8_t *licence, size_t len, const char *serial,
                             const char *domain, uint64_t now, uint8_t *id, size_t cap, size_t *id_len);
    /* A message to send, at QoS 0, on d2c/{serial}/cfg/<type>: false if it
     * couldn't go now, and recon_flush() tries again. */
    bool (*send)(void *ctx, recon_type_t type, const uint8_t *payload, size_t len);
    /* A domain's new content, stored: from the cloud, or a local edit. Not
     * at a start, nor after a rebase, which keeps the content. */
    void (*apply)(void *ctx, const char *domain, uint32_t schema, const uint8_t *content, size_t len);
    /* Storage: records by number. read gives up to len bytes of a record
     * from offset, and how many it gave, or -1 if there is no record.
     * write replaces a record with head followed by body, atomically:
     * after a power failure the record is the old one or the new one,
     * never a mix. false if it couldn't, and then the record is the old. */
    long (*read)(void *ctx, uint32_t id, size_t offset, uint8_t *buf, size_t len);
    bool (*write)(void *ctx, uint32_t id, const uint8_t *head, size_t head_len, const uint8_t *body,
                  size_t body_len);
    /* len random bytes, for the device's life (2.3). */
    void (*random)(void *ctx, uint8_t *out, size_t len);
    /* Or NULL: a content the device rejects before the application sees
     * it, larger than a domain may be (too_large) or not deterministic
     * CBOR, from the cloud or a local edit. */
    void (*rejected)(void *ctx, const char *domain, uint32_t schema, size_t len, bool too_large);
    /* Or NULL: may a change from the cloud be stored now (CMD-4)? Asked
     * once it is found valid and made for the domain's state, before
     * anything is written. slot is the domain's place, which it keeps; off:
     * the change empties a domain that isn't empty. false: it is dropped
     * without an answer, and the cloud sends it again. */
    bool (*may_change)(void *ctx, unsigned slot, const char *domain, bool off);
} recon_hooks_t;

/* A domain's record in storage, its header: what RAM keeps of it too. Its
 * content follows it in the record. */
typedef struct {
    uint8_t format;             /* the record's format, for later firmware */
    uint8_t name_len;
    uint8_t slot;
    uint8_t has_from;           /* converted by a firmware update, not yet reported as applied */
    uint16_t len;               /* the content's */
    uint8_t on_trial;           /* a change from the cloud on trial: what it had is in RECON_ID_TRIAL */
    uint8_t has_back;           /* a change taken back: back, in every report until the next */
    uint32_t crc;               /* the record's, with its content */
    uint32_t schema;
    uint32_t n;                 /* the last change from the cloud applied */
    uint32_t e;                 /* local edits since */
    uint32_t from_schema;
    uint32_t edit_seq;          /* the audit event of the last local edit */
    uint32_t trial_n;           /* on trial: the state before the change, n and e */
    uint32_t trial_e;
    uint32_t back;              /* the change taken back */
    uint16_t trial_len;         /* on trial: the content before's length and hash */
    uint16_t reserved;
    uint64_t edited_at;         /* its time: the last time trusted, after a restart */
    uint8_t hash[RECON_HASH_BYTES];
    uint8_t from_hash[RECON_HASH_BYTES];
    uint8_t trial_hash[RECON_HASH_BYTES];
    char name[RECON_NAME_BYTES + 1];
} recon_head_t;

/* The record of a domain's content before a change on trial, its fixed
 * part; the content follows it. */
typedef struct {
    uint8_t format;
    uint8_t slot;
    uint16_t len;
    uint32_t crc;
} recon_trial_t;

/* What recon_fall_back() did. */
typedef enum {
    RECON_FALLBACK_NONE,        /* nothing the cloud's to take back: n 0, or local edits */
    RECON_FALLBACK_BEFORE,      /* the change on trial taken back: the content before it */
    RECON_FALLBACK_INITIAL,     /* content that had passed taken back: the initial content at n 0 */
} recon_fallback_t;

#if RECON_AUDIT_EVENTS
/* An audit event's record. A void one marks an event whose edit never
 * happened, as power failed between the two writes. */
typedef struct {
    uint8_t format;
    uint8_t is_void;
    uint8_t domain;             /* its domain's slot */
    uint8_t licence_len;
    int32_t reason;             /* -1: none */
    uint32_t seq;
    uint32_t schema;
    uint32_t n;
    uint32_t e;
    uint32_t lost;              /* the events lost so far, with this one written */
    uint32_t crc;               /* the record's */
    uint64_t at;
    uint8_t before[RECON_HASH_BYTES];
    uint8_t after[RECON_HASH_BYTES];
    uint8_t licence[RECON_LICENCE_ID_BYTES];
} recon_event_t;
#endif

/* The counters' record. Without it, the device starts a new life: its
 * storage is new, or was lost (2.3). */
typedef struct {
    uint8_t format;
    uint32_t report_block;      /* reports are numbered block * 65536 + count */
    uint32_t acked;             /* the audit's events up to this one are stored in the cloud */
    uint32_t lost;
    uint32_t life;              /* random, not 0: the numbers above are this life's */
    uint32_t crc;               /* the record's */
} recon_counts_t;

typedef struct {
    recon_head_t head;
    uint64_t sent;              /* the report it was last sent in, until acknowledged; 0 once it is */
    uint32_t rejected;          /* a change it refused, owed in a report */
    bool has_rejected;
    bool owed;                  /* a report of it is owed */
    bool fetched;               /* its content is owed, as fetched */
    bool trial;                 /* the cloud's changes to it go on trial (recon_trial) */
} recon_domain_t;

typedef struct {
    const recon_hooks_t *hooks;
    const char *serial;
    bool online;
    uint8_t count;
    recon_domain_t domains[RECON_MAX_DOMAINS];   /* in the order of their names' CBOR encodings */
    recon_counts_t counts;
    uint8_t damaged;            /* records found damaged at the start, and dropped */
    uint32_t in_block;          /* the reports in this block */
    uint64_t full;              /* a full report waiting for its acknowledgement */
    bool owe_full;              /* a full report is owed */
#if RECON_LOCAL_EDITS
    uint64_t trusted_time;
#endif
#if RECON_AUDIT_EVENTS
    uint32_t next_seq;
    uint16_t queued;            /* events stored and not yet acknowledged */
    bool owe_audit;             /* an audit batch is owed */
#endif
    uint8_t buf[RECON_MAX_PACKET];   /* the message being written, or a content being moved */
} recon_device_t;

/* The device at a start: what storage holds, a new block of report
 * numbers, and the recovery of a local edit that power cut short. Empty
 * storage, or storage without the counters, is a new life (2.3).
 * RECON_E_STORAGE if storage refused a write: the domains it has can be
 * read, but nothing may be sent, received or edited, as the numbers aren't
 * kept, until a later call says RECON_OK. */
recon_result_t recon_init(recon_device_t *dev, const recon_hooks_t *hooks, const char *serial);

/* Manufacture, or a firmware update that brings a domain: its first
 * content, n and e at 0. */
recon_result_t recon_add_domain(recon_device_t *dev, const char *name, uint32_t schema,
                                const uint8_t *content, size_t len);
/* A domain's content, read into buf: its length, or -1. */
long recon_read_content(const recon_device_t *dev, const char *name, uint8_t *buf, size_t cap);
/* A firmware update that moves a domain to a later schema: the firmware
 * converts the content, read with recon_read_content, in its own buffer
 * (2.7), and gives it here. */
recon_result_t recon_update_schema(recon_device_t *dev, const char *name, uint32_t schema,
                                   const uint8_t *content, size_t len);

/* What the device owes the cloud, it sends with recon_flush(): the calls
 * below only mark it, so a message from the cloud can be taken where
 * nothing can be sent, as inside the client's read. */
void recon_connect(recon_device_t *dev);
void recon_disconnect(recon_device_t *dev);
/* The state's digest, for the registration (RCN-4): the hash of the
 * deterministic CBOR map of each domain's name to [schema, content hash].
 * false if it doesn't fit the message buffer, which a full report would
 * not either. */
bool recon_state_digest(recon_device_t *dev, uint8_t out[RECON_HASH_BYTES]);
/* The resend timer: true if something is owed again. */
bool recon_resend(recon_device_t *dev);
/* A message from the cloud, on c2d/{serial}/cfg/<type>. */
void recon_receive(recon_device_t *dev, recon_type_t type, const uint8_t *payload, size_t len);
/* Send what is owed, each report with what its domains have now: false
 * if the send hook couldn't take a message, and the rest stays owed. */
bool recon_flush(recon_device_t *dev);

/* The fallback (step 19; docs/config-reconciliation.md, 2.5). At each
 * start, the domains whose changes from the cloud go on trial: until a
 * connection is answered, the content before is kept beside the new. */
recon_result_t recon_trial(recon_device_t *dev, const char *name);
/* A connection's registration answered: what is on trial passes. false if
 * storage refused a write: it stays on trial, for the next answer. */
bool recon_answered(recon_device_t *dev);
/* After so many attempts with the domain's content that weren't
 * answered: back to the content before the change on trial, or, from the
 * cloud's content that had passed, to initial (NULL: the empty map) at n
 * 0. Applied, and each report of the domain names the change taken back,
 * *rejected, until the next change is applied. RECON_FALLBACK_NONE for the
 * device's own content, or if storage refused the write. */
recon_fallback_t recon_fall_back(recon_device_t *dev, const char *name, const uint8_t *initial, size_t len,
                                 uint32_t *rejected);

/* A technician's edit, with a licence; reason is the tool's, or -1. */
recon_result_t recon_local_edit(recon_device_t *dev, const char *domain, const uint8_t *content, size_t len,
                                const uint8_t *licence, size_t licence_len, uint64_t now, int32_t reason);

#endif
