/* The device's side of configuration reconciliation: device.py in C, with
 * what survives a restart in the platform's storage. */
#include "recon_device.h"

#include <stddef.h>
#include <string.h>

#include "recon_cbor.h"

#define V 1                 /* the protocol's version, in every payload */
#define NONE UINT64_MAX
#define BLOCK 0x10000u      /* report numbers in a block */
#define FORMAT 3            /* the records' format: 2 with their CRC, 3 with the fallback's trial */

/* --- Domains in RAM ------------------------------------------------------------------ */

static int find(const recon_device_t *dev, const uint8_t *name, size_t len)
{
    for (int i = 0; i < dev->count; i++) {
        const recon_head_t *h = &dev->domains[i].head;
        if (h->name_len == len && memcmp(h->name, name, len) == 0) {
            return i;
        }
    }
    return -1;
}

static int find_text(const recon_device_t *dev, recon_span_t name)
{
    return find(dev, name.p, name.len);
}

#if RECON_AUDIT_EVENTS
static int by_slot(const recon_device_t *dev, unsigned slot)
{
    for (int i = 0; i < dev->count; i++) {
        if (dev->domains[i].head.slot == slot) {
            return i;
        }
    }
    return -1;
}
#endif

/* Text keys in CBOR's order: shorter first, then by bytes. */
static bool before(const char *a, size_t alen, const char *b, size_t blen)
{
    return alen != blen ? alen < blen : memcmp(a, b, alen) < 0;
}

/* Into RAM, in the order of the names' encodings, so a report writes its
 * domains in CBOR's key order. */
static void insert(recon_device_t *dev, const recon_head_t *h)
{
    int at = dev->count;
    while (at > 0 && before(h->name, h->name_len, dev->domains[at - 1].head.name, dev->domains[at - 1].head.name_len)) {
        at--;
    }
    memmove(&dev->domains[at + 1], &dev->domains[at], (size_t)(dev->count - at) * sizeof dev->domains[0]);
    dev->domains[at].head = *h;
    dev->domains[at].sent = 0;
    dev->count++;
}

/* Deterministic CBOR, no larger than a domain may be, and valid in its
 * schema. */
static bool acceptable(const recon_device_t *dev, const char *name, uint32_t schema, const uint8_t *content,
                       size_t len)
{
    bool too_large = len > RECON_DOMAIN_BYTES;
    if (too_large || !recon_cbor_check(content, len)) {
        if (dev->hooks->rejected != NULL) {
            dev->hooks->rejected(dev->hooks->ctx, name, schema, len, too_large);
        }
        return false;
    }
    return dev->hooks->valid(dev->hooks->ctx, name, schema, content, len);
}

/* --- Storage ---------------------------------------------------------------------------- */

/* CRC-32 (IEEE 802.3), four bits at a time: a table of 64 bytes, for a
 * start that checks every record. Continues crc, as zlib's does. */
static uint32_t crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    static const uint32_t nibble[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
    };
    crc = ~crc;
    while (n-- > 0) {
        crc ^= *p++;
        crc = (crc >> 4) ^ nibble[crc & 15u];
        crc = (crc >> 4) ^ nibble[crc & 15u];
    }
    return ~crc;
}

/* A record's CRC: its fixed part, with the CRC's field 0, then its body.
 * The bytes as written, padding too, so they read back the same. */
static uint32_t record_crc(const void *fixed, size_t size, uint32_t *field, const uint8_t *body, size_t len)
{
    uint32_t kept = *field;
    *field = 0;
    uint32_t crc = crc32(crc32(0, (const uint8_t *)fixed, size), body, len);
    *field = kept;
    return crc;
}

/* A domain's record: its header and its content, at once (2.5). */
static bool write_domain(recon_device_t *dev, const recon_head_t *h, const uint8_t *content, size_t len)
{
    recon_head_t sealed = *h;
    sealed.crc = record_crc(&sealed, sizeof sealed, &sealed.crc, content, len);
    return dev->hooks->write(dev->hooks->ctx, RECON_ID_DOMAIN(h->slot), (const uint8_t *)&sealed, sizeof sealed,
                             content, len);
}

/* A domain's content, if it is still the one its header names: the start
 * checked the record whole, so a later fault shows here. */
static long read_content(const recon_device_t *dev, int i, uint8_t *buf, size_t cap)
{
    const recon_head_t *h = &dev->domains[i].head;
    uint8_t hash[RECON_HASH_BYTES];
    if (h->len > cap) {
        return -1;
    }
    long got = dev->hooks->read(dev->hooks->ctx, RECON_ID_DOMAIN(h->slot), sizeof *h, buf, h->len);
    if (got != (long)h->len) {
        return -1;
    }
    dev->hooks->hash(dev->hooks->ctx, buf, h->len, hash);
    return memcmp(hash, h->hash, RECON_HASH_BYTES) == 0 ? got : -1;
}

static bool write_counts(recon_device_t *dev)
{
    dev->counts.crc = record_crc(&dev->counts, sizeof dev->counts, &dev->counts.crc, NULL, 0);
    return dev->hooks->write(dev->hooks->ctx, RECON_ID_COUNTS, (const uint8_t *)&dev->counts, sizeof dev->counts,
                             NULL, 0);
}

#if RECON_AUDIT_EVENTS
/* The event with this number, if its slot still holds it and its edit
 * happened. */
static bool read_event(const recon_device_t *dev, uint32_t seq, recon_event_t *ev)
{
    long got = dev->hooks->read(dev->hooks->ctx, RECON_ID_EVENT(seq), 0, (uint8_t *)ev, sizeof *ev);
    return got == (long)sizeof *ev && ev->format == FORMAT && ev->seq == seq && !ev->is_void &&
           ev->crc == record_crc(ev, sizeof *ev, &ev->crc, NULL, 0);
}

/* Is the event with this number queued? Its record's first fields only. */
static bool queued(const recon_device_t *dev, uint32_t seq)
{
    recon_event_t ev;
    size_t len = offsetof(recon_event_t, schema);
    long got = dev->hooks->read(dev->hooks->ctx, RECON_ID_EVENT(seq), 0, (uint8_t *)&ev, len);
    return got == (long)len && ev.format == FORMAT && ev.seq == seq && !ev.is_void && seq > dev->counts.acked;
}

/* An event's record, as record id: its own, RECON_ID_EVENT(seq), or the
 * one it replaces when a damaged record is voided in place. */
static bool write_event_at(recon_device_t *dev, uint32_t id, const recon_event_t *ev)
{
    recon_event_t sealed = *ev;
    sealed.crc = record_crc(&sealed, sizeof sealed, &sealed.crc, NULL, 0);
    return dev->hooks->write(dev->hooks->ctx, id, (const uint8_t *)&sealed, sizeof sealed, NULL, 0);
}

static bool write_event(recon_device_t *dev, const recon_event_t *ev)
{
    return write_event_at(dev, RECON_ID_EVENT(ev->seq), ev);
}

/* The oldest event that may still be queued. */
static uint32_t oldest(const recon_device_t *dev)
{
    uint32_t from = dev->counts.acked + 1;
    if (dev->next_seq > RECON_AUDIT_EVENTS && dev->next_seq - RECON_AUDIT_EVENTS > from) {
        from = dev->next_seq - RECON_AUDIT_EVENTS;
    }
    return from;
}
#endif

/* --- A start ------------------------------------------------------------------------------ */

static void count_damaged(recon_device_t *dev)
{
    if (dev->damaged < UINT8_MAX) {
        dev->damaged++;
    }
}

/* Is the domain record in slot, whose header h is got bytes, whole: its
 * fields within their limits, its content deterministic CBOR that hashes
 * as the header says, and the CRC over both right? */
static bool domain_ok(recon_device_t *dev, unsigned slot, recon_head_t *h, long got)
{
    if (got != (long)sizeof *h || h->format != FORMAT || h->slot != slot || h->name_len == 0 ||
        h->name_len > RECON_NAME_BYTES || h->name[h->name_len] != '\0' || h->len > RECON_DOMAIN_BYTES ||
        h->len > sizeof dev->buf || h->on_trial > 1U || h->has_back > 1U || h->trial_len > RECON_DOMAIN_BYTES) {
        return false;
    }
    uint8_t hash[RECON_HASH_BYTES];
    got = dev->hooks->read(dev->hooks->ctx, RECON_ID_DOMAIN(slot), sizeof *h, dev->buf, h->len);
    if (got != (long)h->len || h->crc != record_crc(h, sizeof *h, &h->crc, dev->buf, h->len) ||
        !recon_cbor_check(dev->buf, h->len)) {
        return false;
    }
    dev->hooks->hash(dev->hooks->ctx, dev->buf, h->len, hash);
    return memcmp(hash, h->hash, RECON_HASH_BYTES) == 0;
}

recon_result_t recon_init(recon_device_t *dev, const recon_hooks_t *hooks, const char *serial)
{
    memset(dev, 0, sizeof *dev);
    dev->hooks = hooks;
    dev->serial = serial;
    long got = hooks->read(hooks->ctx, RECON_ID_COUNTS, 0, (uint8_t *)&dev->counts, sizeof dev->counts);
    if (got != (long)sizeof dev->counts || dev->counts.format != FORMAT || dev->counts.life == 0 ||
        dev->counts.crc != record_crc(&dev->counts, sizeof dev->counts, &dev->counts.crc, NULL, 0)) {
        if (got >= 0) {
            count_damaged(dev);   /* there, but not the counters */
        }
        /* A new life: the storage is new, or lost its counters. Its
         * numbers start again, under a random life the cloud hasn't seen
         * (2.3); the domains keep what storage has of them. */
        memset(&dev->counts, 0, sizeof dev->counts);
        dev->counts.format = FORMAT;
        hooks->random(hooks->ctx, (uint8_t *)&dev->counts.life, sizeof dev->counts.life);
        if (dev->counts.life == 0) {
            dev->counts.life = 1;   /* 0 is no life; a random source that gave nothing gives one */
        }
    }
    /* A new block of report numbers: the start's one write of the counters,
     * so numbers rise across restarts without a write for each report. A
     * write refused, here or below, ends nothing: what storage has is read
     * all the same, for the application (2.5). */
    dev->counts.report_block++;
    bool kept = write_counts(dev);
#if RECON_AUDIT_EVENTS
    bool dropped[RECON_MAX_DOMAINS];   /* a domain damaged: its events can't be sent, so are lost */
    uint32_t lost = 0;
    memset(dropped, 0, sizeof dropped);
#endif
    for (unsigned slot = 0; slot < RECON_MAX_DOMAINS; slot++) {
        recon_head_t h;
        got = hooks->read(hooks->ctx, RECON_ID_DOMAIN(slot), 0, (uint8_t *)&h, sizeof h);
        if (got < 0) {
            continue;   /* none */
        }
        if (!domain_ok(dev, slot, &h, got)) {
            /* As if missing: the application starts it again, and the
             * cloud sends it again (RCN-14). */
            count_damaged(dev);
#if RECON_AUDIT_EVENTS
            dropped[slot] = true;
#endif
            continue;
        }
        insert(dev, &h);
#if RECON_LOCAL_EDITS
        if (h.edited_at > dev->trusted_time) {
            dev->trusted_time = h.edited_at;
        }
#endif
    }
#if RECON_AUDIT_EVENTS
    dev->next_seq = dev->counts.acked + 1;
    for (int i = 0; i < dev->count; i++) {
        if (dev->domains[i].head.edit_seq >= dev->next_seq) {
            dev->next_seq = dev->domains[i].head.edit_seq + 1;
        }
    }
    for (unsigned k = 0; k < RECON_AUDIT_EVENTS; k++) {
        recon_event_t ev;
        got = hooks->read(hooks->ctx, 1u + RECON_MAX_DOMAINS + k, 0, (uint8_t *)&ev, sizeof ev);
        if (got < 0) {
            continue;   /* none */
        }
        if (got != (long)sizeof ev || ev.format != FORMAT || ev.crc != record_crc(&ev, sizeof ev, &ev.crc, NULL, 0)) {
            /* Damaged: none of its fields can be trusted. Lost, unless it
             * looks acknowledged; voided in place, so it counts once. */
            count_damaged(dev);
            lost += (got != (long)sizeof ev || (!ev.is_void && ev.seq > dev->counts.acked)) ? 1U : 0U;
            memset(&ev, 0, sizeof ev);
            ev.format = FORMAT;
            ev.is_void = 1;
            kept = write_event_at(dev, 1u + RECON_MAX_DOMAINS + k, &ev) && kept;
            continue;
        }
        if (ev.lost > dev->counts.lost) {
            dev->counts.lost = ev.lost;   /* events overwritten before power went */
        }
        if (ev.seq >= dev->next_seq) {
            dev->next_seq = ev.seq + 1;
        }
        if (ev.is_void || ev.seq <= dev->counts.acked) {
            continue;
        }
        /* An event is written before its domain: one newer than its
         * domain's last edit is of an edit power cut short, which never
         * happened. Void, as if never written; its count of the lost
         * stays. */
        int i = by_slot(dev, ev.domain);
        if (i < 0 || dev->domains[i].head.edit_seq < ev.seq) {
            lost += (i < 0 && ev.domain < RECON_MAX_DOMAINS && dropped[ev.domain]) ? 1U : 0U;   /* it happened */
            ev.is_void = 1;
            kept = write_event(dev, &ev) && kept;
            continue;
        }
        dev->queued++;
    }
    if (lost > 0) {
        dev->counts.lost += lost;   /* the audit's next batch says so */
        kept = write_counts(dev) && kept;
    }
#endif
    return kept ? RECON_OK : RECON_E_STORAGE;
}

/* --- The factory and firmware updates --------------------------------------------------- */

recon_result_t recon_add_domain(recon_device_t *dev, const char *name, uint32_t schema,
                                const uint8_t *content, size_t len)
{
    size_t nlen = strlen(name);
    if (nlen > RECON_NAME_BYTES || find(dev, (const uint8_t *)name, nlen) >= 0) {
        return RECON_E_DOMAIN;
    }
    if (dev->count >= RECON_MAX_DOMAINS) {
        return RECON_E_FULL;
    }
    if (!acceptable(dev, name, schema, content, len)) {
        return RECON_E_INVALID;
    }
    bool used[RECON_MAX_DOMAINS] = {0};
    for (int i = 0; i < dev->count; i++) {
        used[dev->domains[i].head.slot] = true;
    }
    unsigned slot = 0;
    while (used[slot]) {
        slot++;
    }
    recon_head_t h;
    memset(&h, 0, sizeof h);
    h.format = FORMAT;
    h.slot = (uint8_t)slot;
    h.name_len = (uint8_t)nlen;
    memcpy(h.name, name, nlen);
    h.schema = schema;
    h.len = (uint16_t)len;
    dev->hooks->hash(dev->hooks->ctx, content, len, h.hash);
    if (!write_domain(dev, &h, content, len)) {
        return RECON_E_STORAGE;
    }
    insert(dev, &h);
    return RECON_OK;
}

long recon_read_content(const recon_device_t *dev, const char *name, uint8_t *buf, size_t cap)
{
    int i = find(dev, (const uint8_t *)name, strlen(name));
    return i < 0 ? -1 : read_content(dev, i, buf, cap);
}

recon_result_t recon_update_schema(recon_device_t *dev, const char *name, uint32_t schema,
                                   const uint8_t *content, size_t len)
{
    int i = find(dev, (const uint8_t *)name, strlen(name));
    if (i < 0) {
        return RECON_E_DOMAIN;
    }
    recon_head_t h = dev->domains[i].head;
    if (h.schema == schema) {
        return RECON_OK;
    }
    if (len > RECON_DOMAIN_BYTES || !recon_cbor_check(content, len)) {
        return RECON_E_INVALID;
    }
    /* The counts stay: the cloud converts its record of change n, and with
     * "from" what it has of the content (2.7). */
    h.from_schema = h.schema;
    memcpy(h.from_hash, h.hash, RECON_HASH_BYTES);
    h.has_from = 1;
    h.on_trial = 0;   /* what it had is in the old schema: the new firmware's content stands */
    h.schema = schema;
    h.len = (uint16_t)len;
    dev->hooks->hash(dev->hooks->ctx, content, len, h.hash);
    if (!write_domain(dev, &h, content, len)) {
        return RECON_E_STORAGE;
    }
    dev->domains[i].head = h;
    return RECON_OK;
}

/* --- Reports ------------------------------------------------------------------------------ */

/* One domain's entry: e, n, from, schema, content, rejected, in CBOR's key
 * order. */
static void entry(recon_writer_t *w, const recon_head_t *h)
{
    recon_w_head(w, 5, 4U + (h->has_from ? 1U : 0U) + (h->has_back ? 1U : 0U));
    recon_w_text(w, "e");
    recon_w_uint(w, h->e);
    recon_w_text(w, "n");
    recon_w_uint(w, h->n);
    if (h->has_from != 0U) {
        recon_w_text(w, "from");
        recon_w_head(w, 5, 2);
        recon_w_text(w, "schema");
        recon_w_uint(w, h->from_schema);
        recon_w_text(w, "content");
        recon_w_bytes(w, RECON_CBOR_BSTR, h->from_hash, RECON_HASH_BYTES);
    }
    recon_w_text(w, "schema");
    recon_w_uint(w, h->schema);
    recon_w_text(w, "content");
    recon_w_bytes(w, RECON_CBOR_BSTR, h->hash, RECON_HASH_BYTES);
    if (h->has_back != 0U) {
        recon_w_text(w, "rejected");   /* a change taken back (RCN-22) */
        recon_w_uint(w, h->back);
    }
}

bool recon_state_digest(recon_device_t *dev, uint8_t out[RECON_HASH_BYTES])
{
    recon_writer_t w;

    recon_w_init(&w, dev->buf, sizeof dev->buf);
    recon_w_head(&w, 5, (uint64_t)dev->count);
    for (int i = 0; i < dev->count; i++) {   /* in CBOR's key order already */
        const recon_head_t *h = &dev->domains[i].head;
        recon_w_bytes(&w, RECON_CBOR_TSTR, (const uint8_t *)h->name, h->name_len);
        recon_w_head(&w, 4, 2);
        recon_w_uint(&w, h->schema);
        recon_w_bytes(&w, RECON_CBOR_BSTR, h->hash, RECON_HASH_BYTES);
    }
    if (!w.ok) {
        return false;
    }
    dev->hooks->hash(dev->hooks->ctx, w.buf, w.len, out);
    return true;
}

/* false if the message couldn't go now: what it carries stays owed. One
 * that doesn't fit the buffer is never sent, and isn't owed again. */
static bool send(recon_device_t *dev, recon_type_t type, const recon_writer_t *w)
{
    return !w->ok || dev->hooks->send(dev->hooks->ctx, type, w->buf, w->len);
}

/* A report's number, rising across restarts, so the cloud can tell a late
 * copy of an old report from a new one: the block from storage, the count
 * in RAM. */
static uint64_t next_report(recon_device_t *dev)
{
    if (++dev->in_block == BLOCK) {
        dev->counts.report_block++;   /* the count ran out: a new block */
        (void)write_counts(dev);      /* if it fails, the next start takes a later block anyway */
        dev->in_block = 1;
    }
    return (uint64_t)dev->counts.report_block * BLOCK + dev->in_block;
}

/* A report of the domains marked in want as they are now, or of all with
 * full; with rejected, the number of a change the device refused for
 * itself. */
static bool report(recon_device_t *dev, const bool *want, bool full, uint64_t rejected)
{
    uint64_t seq = next_report(dev);
    int count = 0;
    for (int i = 0; i < dev->count; i++) {
        count += (full || (want != NULL && want[i])) ? 1 : 0;
    }
    recon_writer_t w;
    recon_w_init(&w, dev->buf, sizeof dev->buf);
    /* v, seq, full, life, domains, rejected */
    recon_w_head(&w, 5, 4U + (full ? 1U : 0U) + (rejected != NONE ? 1U : 0U));
    recon_w_text(&w, "v");
    recon_w_uint(&w, V);
    recon_w_text(&w, "seq");
    recon_w_uint(&w, seq);
    if (full) {
        recon_w_text(&w, "full");
        recon_w_bool(&w, true);
    }
    recon_w_text(&w, "life");
    recon_w_uint(&w, dev->counts.life);
    recon_w_text(&w, "domains");
    recon_w_head(&w, 5, (uint64_t)count);
    for (int i = 0; i < dev->count; i++) {
        if (full || (want != NULL && want[i])) {
            const recon_head_t *h = &dev->domains[i].head;
            recon_w_bytes(&w, RECON_CBOR_TSTR, (const uint8_t *)h->name, h->name_len);
            entry(&w, h);
        }
    }
    if (rejected != NONE) {
        recon_w_text(&w, "rejected");
        recon_w_uint(&w, rejected);
    }
    if (!send(dev, RECON_STATE, &w)) {
        return false;
    }
    for (int i = 0; i < dev->count; i++) {
        if (full || (want != NULL && want[i])) {
            dev->domains[i].sent = seq;   /* until acknowledged: a newer report of it replaces this one */
        }
    }
    if (full) {
        dev->full = seq;
    }
    return true;
}

/* A report of domain i is owed, with the number of a change it refused,
 * or NONE. Sent by recon_flush(): until then, what it has then. */
static void report_one(recon_device_t *dev, int i, uint64_t rejected)
{
    if (!dev->online) {
        return;   /* the full report at the next connection has it */
    }
    dev->domains[i].owed = true;
    if (rejected != NONE) {
        dev->domains[i].rejected = (uint32_t)rejected;
        dev->domains[i].has_rejected = true;
    }
}

/* --- The audit -------------------------------------------------------------------------------- */

#if RECON_AUDIT_EVENTS
/* An event: e, n, at, seq, after, before, domain, reason, schema,
 * licence, in CBOR's key order. */
static void event(recon_writer_t *w, const recon_device_t *dev, const recon_event_t *ev)
{
    const recon_head_t *h = &dev->domains[by_slot(dev, ev->domain)].head;
    recon_w_head(w, 5, 9 + (ev->reason >= 0));
    recon_w_text(w, "e");
    recon_w_uint(w, ev->e);
    recon_w_text(w, "n");
    recon_w_uint(w, ev->n);
    recon_w_text(w, "at");
    recon_w_uint(w, ev->at);
    recon_w_text(w, "seq");
    recon_w_uint(w, ev->seq);
    recon_w_text(w, "after");
    recon_w_bytes(w, RECON_CBOR_BSTR, ev->after, RECON_HASH_BYTES);
    recon_w_text(w, "before");
    recon_w_bytes(w, RECON_CBOR_BSTR, ev->before, RECON_HASH_BYTES);
    recon_w_text(w, "domain");
    recon_w_bytes(w, RECON_CBOR_TSTR, (const uint8_t *)h->name, h->name_len);
    if (ev->reason >= 0) {
        recon_w_text(w, "reason");
        recon_w_uint(w, (uint64_t)ev->reason);
    }
    recon_w_text(w, "schema");
    recon_w_uint(w, ev->schema);
    recon_w_text(w, "licence");
    recon_w_bytes(w, RECON_CBOR_TSTR, ev->licence, ev->licence_len);
}

/* The audit's head: v, life, lost, events, with an array of count. */
static void audit_head(recon_writer_t *w, const recon_device_t *dev, uint32_t count)
{
    recon_w_head(w, 5, 4);
    recon_w_text(w, "v");
    recon_w_uint(w, V);
    recon_w_text(w, "life");
    recon_w_uint(w, dev->counts.life);
    recon_w_text(w, "lost");
    recon_w_uint(w, dev->counts.lost);
    recon_w_text(w, "events");
    recon_w_head(w, 4, count);
}

/* The audit is owed, if there is something to say. */
static void send_audit(recon_device_t *dev)
{
    if (dev->online && (dev->queued > 0 || dev->counts.lost > 0)) {
        dev->owe_audit = true;
    }
}

/* The oldest events that fit one packet, with the count of those lost;
 * the next ones once these are acknowledged (2.3). Read from storage
 * twice: to count what fits, then to write it. */
static bool write_audit(recon_device_t *dev)
{
    recon_event_t ev;
    size_t events = 0;
    uint32_t count = 0, last = 0;
    for (uint32_t seq = oldest(dev); seq < dev->next_seq; seq++) {
        if (!read_event(dev, seq, &ev)) {
            continue;
        }
        recon_writer_t c, h;
        recon_w_init(&c, NULL, 0);
        event(&c, dev, &ev);
        recon_w_init(&h, NULL, 0);
        audit_head(&h, dev, count + 1);
        if (count > 0 && h.len + events + c.len > RECON_MAX_PACKET) {
            break;
        }
        events += c.len;
        count++;
        last = seq;
    }
    recon_writer_t w;
    recon_w_init(&w, dev->buf, sizeof dev->buf);
    audit_head(&w, dev, count);
    for (uint32_t seq = oldest(dev); count > 0 && seq <= last; seq++) {
        if (read_event(dev, seq, &ev)) {
            event(&w, dev, &ev);
        }
    }
    return send(dev, RECON_AUDIT, &w);
}

static void audit_ack(recon_device_t *dev, uint64_t seq)
{
    if (seq <= dev->counts.acked || seq >= dev->next_seq) {
        return;
    }
    uint32_t acked = dev->counts.acked;
    dev->counts.acked = (uint32_t)seq;
    if (!write_counts(dev)) {
        dev->counts.acked = acked;   /* stays queued: the next acknowledgement */
        return;
    }
    dev->queued = 0;
    for (uint32_t s = oldest(dev); s < dev->next_seq; s++) {
        dev->queued += queued(dev, s);
    }
    if (dev->queued > 0) {
        send_audit(dev);   /* the next batch */
    }
}
#endif

/* --- The connection ----------------------------------------------------------------------- */

void recon_connect(recon_device_t *dev)
{
    dev->online = true;
    dev->owe_full = true;
#if RECON_AUDIT_EVENTS
    send_audit(dev);
#endif
}

void recon_disconnect(recon_device_t *dev)
{
    dev->online = false;
    dev->owe_full = false;   /* nothing owed to a connection that is gone */
#if RECON_AUDIT_EVENTS
    dev->owe_audit = false;
#endif
    for (int i = 0; i < dev->count; i++) {
        dev->domains[i].owed = dev->domains[i].has_rejected = dev->domains[i].fetched = false;
    }
}

bool recon_resend(recon_device_t *dev)
{
    if (!dev->online) {
        return false;
    }
    bool sent = false;
    if (dev->full != 0) {
        dev->owe_full = true;
        sent = true;
    } else {
        /* What the domains have now, numbered anew: the latest state is all
         * that matters, so no copy of an older report is kept. */
        for (int i = 0; i < dev->count; i++) {
            if (dev->domains[i].sent != 0) {
                dev->domains[i].owed = true;
                sent = true;
            }
        }
    }
#if RECON_AUDIT_EVENTS
    if (dev->queued > 0) {
        dev->owe_audit = true;
        sent = true;
    }
#endif
    return sent;
}

/* The content of domain i, as fetched. */
static bool write_content(recon_device_t *dev, int i)
{
    const recon_head_t *h = &dev->domains[i].head;
    recon_writer_t w;
    recon_w_init(&w, dev->buf, sizeof dev->buf);
    recon_w_head(&w, 5, 4);   /* v, domain, schema, content */
    recon_w_text(&w, "v");
    recon_w_uint(&w, V);
    recon_w_text(&w, "domain");
    recon_w_bytes(&w, RECON_CBOR_TSTR, (const uint8_t *)h->name, h->name_len);
    recon_w_text(&w, "schema");
    recon_w_uint(&w, h->schema);
    recon_w_text(&w, "content");
    recon_w_head(&w, RECON_CBOR_BSTR, h->len);
    /* The content, from storage straight into the message. */
    if (!w.ok || read_content(dev, i, w.buf + w.len, w.cap - w.len) < 0) {
        return true;   /* can't be written: not owed again */
    }
    w.len += h->len;
    return send(dev, RECON_CONTENT, &w);
}

bool recon_flush(recon_device_t *dev)
{
    if (!dev->online) {
        return true;
    }
    if (dev->owe_full) {
        if (!report(dev, NULL, true, NONE)) {
            return false;
        }
        dev->owe_full = false;
        for (int i = 0; i < dev->count; i++) {
            dev->domains[i].owed = false;   /* the full report has them, but not a refusal */
        }
    }
    /* A refusal goes in a report of its own domain, as it names one change. */
    for (int i = 0; i < dev->count; i++) {
        recon_domain_t *d = &dev->domains[i];
        if (d->has_rejected) {
            bool want[RECON_MAX_DOMAINS] = {0};
            want[i] = true;
            if (!report(dev, want, false, d->rejected)) {
                return false;
            }
            d->has_rejected = d->owed = false;
        }
    }
    bool want[RECON_MAX_DOMAINS] = {0}, any = false;
    for (int i = 0; i < dev->count; i++) {
        want[i] = dev->domains[i].owed;
        any = any || want[i];
    }
    if (any) {
        if (!report(dev, want, false, NONE)) {
            return false;
        }
        for (int i = 0; i < dev->count; i++) {
            dev->domains[i].owed = false;
        }
    }
    for (int i = 0; i < dev->count; i++) {
        if (dev->domains[i].fetched) {
            if (!write_content(dev, i)) {
                return false;
            }
            dev->domains[i].fetched = false;
        }
    }
#if RECON_AUDIT_EVENTS
    if (dev->owe_audit) {
        if ((dev->queued > 0 || dev->counts.lost > 0) && !write_audit(dev)) {
            return false;
        }
        dev->owe_audit = false;
    }
#endif
    return true;
}

/* --- From the cloud ------------------------------------------------------------------------ */

static bool get_uint(recon_span_t msg, const char *key, uint64_t *out)
{
    recon_span_t v;
    return recon_cbor_get(msg, key, &v) && recon_cbor_uint(v, out);
}

static bool get_bytes(recon_span_t msg, const char *key, int major, recon_span_t *out)
{
    recon_span_t v;
    return recon_cbor_get(msg, key, &v) && recon_cbor_bytes(v, major, out);
}

static void fetch(recon_device_t *dev, recon_span_t msg)
{
    recon_span_t name, hash;
    if (!get_bytes(msg, "domain", RECON_CBOR_TSTR, &name) || !get_bytes(msg, "hash", RECON_CBOR_BSTR, &hash)) {
        return;
    }
    int i = find_text(dev, name);
    if (i < 0) {
        return;
    }
    const recon_head_t *h = &dev->domains[i].head;
    if (hash.len != RECON_HASH_BYTES || memcmp(hash.p, h->hash, RECON_HASH_BYTES) != 0) {
        /* The cloud's view is old: a newer report of this domain was lost.
         * Its current state answers. */
        report_one(dev, i, NONE);
        return;
    }
    if (dev->online) {
        dev->domains[i].fetched = true;   /* owed: until its content changes */
    }
}

/* A change, identified by its domain and n. The report that follows is
 * its answer; only a change refused for itself says so, with rejected. */
/* --- The fallback (step 19) ------------------------------------------------------------- */

/* Domain i's content as it is, into its trial record, and h on trial:
 * written before the domain's record, so power failing between leaves a
 * trial record no header names. */
static bool keep_before(recon_device_t *dev, int i, recon_head_t *h)
{
    long got = read_content(dev, i, dev->buf, sizeof dev->buf);
    if (got < 0) {
        return false;
    }
    recon_trial_t t;
    memset(&t, 0, sizeof t);
    t.format = FORMAT;
    t.slot = h->slot;
    t.len = (uint16_t)got;
    t.crc = record_crc(&t, sizeof t, &t.crc, dev->buf, (size_t)got);
    if (!dev->hooks->write(dev->hooks->ctx, RECON_ID_TRIAL(h->slot), (const uint8_t *)&t, sizeof t, dev->buf,
                           (size_t)got)) {
        return false;
    }
    h->on_trial = 1;
    h->trial_n = h->n;
    h->trial_e = h->e;
    h->trial_len = (uint16_t)got;
    memcpy(h->trial_hash, h->hash, RECON_HASH_BYTES);
    return true;
}

/* Domain i's content before its change on trial, into dev->buf: its
 * length, or -1 if the record isn't whole or isn't the one the header
 * names. */
static long read_before(recon_device_t *dev, int i)
{
    const recon_head_t *h = &dev->domains[i].head;
    recon_trial_t t;
    uint8_t hash[RECON_HASH_BYTES];
    if (h->trial_len > sizeof dev->buf ||
        dev->hooks->read(dev->hooks->ctx, RECON_ID_TRIAL(h->slot), 0, (uint8_t *)&t, sizeof t) != (long)sizeof t ||
        t.format != FORMAT || t.slot != h->slot || t.len != h->trial_len ||
        dev->hooks->read(dev->hooks->ctx, RECON_ID_TRIAL(h->slot), sizeof t, dev->buf, t.len) != (long)t.len ||
        t.crc != record_crc(&t, sizeof t, &t.crc, dev->buf, t.len)) {
        return -1;
    }
    dev->hooks->hash(dev->hooks->ctx, dev->buf, t.len, hash);
    return memcmp(hash, h->trial_hash, RECON_HASH_BYTES) == 0 ? (long)t.len : -1;
}

recon_result_t recon_trial(recon_device_t *dev, const char *name)
{
    int i = find(dev, (const uint8_t *)name, strlen(name));
    if (i < 0) {
        return RECON_E_DOMAIN;
    }
    dev->domains[i].trial = true;
    return RECON_OK;
}

bool recon_answered(recon_device_t *dev)
{
    bool ok = true;
    for (int i = 0; i < dev->count; i++) {
        recon_head_t h = dev->domains[i].head;
        if (!h.on_trial) {
            continue;
        }
        h.on_trial = 0;   /* passed: its record without the trial */
        long got = read_content(dev, i, dev->buf, sizeof dev->buf);
        if (got < 0 || !write_domain(dev, &h, dev->buf, (size_t)got)) {
            ok = false;
            continue;
        }
        dev->domains[i].head = h;
    }
    return ok;
}

recon_fallback_t recon_fall_back(recon_device_t *dev, const char *name, const uint8_t *initial, size_t len,
                                 uint32_t *rejected)
{
    static const uint8_t empty[] = { 0xa0 };
    int i = find(dev, (const uint8_t *)name, strlen(name));
    if (i < 0) {
        return RECON_FALLBACK_NONE;
    }
    recon_head_t h = dev->domains[i].head;
    recon_fallback_t level = RECON_FALLBACK_NONE;
    const uint8_t *bytes = NULL;
    long got = h.on_trial ? read_before(dev, i) : -1;
    if (got >= 0) {
        level = RECON_FALLBACK_BEFORE;
        bytes = dev->buf;
        len = (size_t)got;
        h.n = h.trial_n;
        h.e = h.trial_e;
        memcpy(h.hash, h.trial_hash, RECON_HASH_BYTES);
    } else if (h.n > 0 && h.e == 0) {
        /* The cloud's content, passed or its trial record lost: the
         * initial content, as a new device has it. */
        level = RECON_FALLBACK_INITIAL;
        bytes = initial != NULL ? initial : empty;
        len = initial != NULL ? len : sizeof empty;
        h.n = 0;
        dev->hooks->hash(dev->hooks->ctx, bytes, len, h.hash);
    } else {
        return RECON_FALLBACK_NONE;   /* the device's own: the factory's or a technician's */
    }
    h.back = dev->domains[i].head.n;
    h.has_back = 1;
    h.on_trial = 0;
    h.has_from = 0;
    h.len = (uint16_t)len;
    if (!write_domain(dev, &h, bytes, len)) {
        return RECON_FALLBACK_NONE;
    }
    dev->domains[i].head = h;
    dev->domains[i].fetched = false;
    dev->hooks->apply(dev->hooks->ctx, h.name, h.schema, bytes, len);
    report_one(dev, i, NONE);   /* offline: the next full report says it */
    if (rejected != NULL) {
        *rejected = h.back;
    }
    return level;
}

/* The empty map, the only content of one byte: off, or the built-in values
 * (RCN-21). */
static bool is_empty(const uint8_t *content, size_t len)
{
    return len == 1U && content[0] == 0xa0U;
}

static void change(recon_device_t *dev, recon_span_t msg)
{
    recon_span_t name, expect, content, rebase;
    uint64_t n, schema, en, ee, count;
    if (!get_bytes(msg, "domain", RECON_CBOR_TSTR, &name) || !get_uint(msg, "n", &n)
        || !get_uint(msg, "schema", &schema) || !recon_cbor_get(msg, "expect", &expect)
        || !recon_cbor_array(expect, &count, &expect) || count != 2 || !recon_cbor_uint(expect, &en)
        || !recon_cbor_next(&expect) || !recon_cbor_uint(expect, &ee)) {
        return;
    }
    int i = find_text(dev, name);
    if (i < 0) {
        return;
    }
    recon_head_t h = dev->domains[i].head;
    if (h.n == n) {
        report_one(dev, i, NONE);   /* a resent copy of a change applied: answered again */
        return;
    }
    /* The state the change was made for, by the two writers' counts: the
     * device never decides (2.5). */
    if (schema != h.schema || en != h.n || ee != h.e) {
        report_one(dev, i, NONE);
        return;
    }
    const uint8_t *bytes;
    size_t len;
    bool adopt = get_bytes(msg, "rebase", RECON_CBOR_BSTR, &rebase);
    if (adopt) {
        /* Adopting the device's own content: only its hash comes (2.6). The
         * record is written whole, so its content is read to go with it. */
        long got = -1;
        if (rebase.len == RECON_HASH_BYTES && memcmp(rebase.p, h.hash, RECON_HASH_BYTES) == 0) {
            got = read_content(dev, i, dev->buf, sizeof dev->buf);
        }
        if (got < 0) {
            report_one(dev, i, n);
            return;
        }
        bytes = dev->buf;
        len = (size_t)got;
    } else if (get_bytes(msg, "content", RECON_CBOR_BSTR, &content)
               && acceptable(dev, h.name, h.schema, content.p, content.len)) {
        bytes = content.p;
        len = content.len;
    } else {
        report_one(dev, i, n);
        return;
    }
    /* From here on it is written. Too many are dropped, but never the one
     * that switches the domain off (CMD-4). */
    if (dev->hooks->may_change != NULL
        && !dev->hooks->may_change(dev->hooks->ctx, h.slot, h.name, is_empty(bytes, len) && h.len != 1U)) {
        return;   /* not applied: the cloud resends it */
    }
    if (!adopt) {
        if (dev->domains[i].trial && !h.on_trial && !keep_before(dev, i, &h)) {
            return;   /* the same */
        }
        h.len = (uint16_t)len;
        dev->hooks->hash(dev->hooks->ctx, bytes, len, h.hash);
    }
    h.n = (uint32_t)n;   /* the newest change applied: the cloud knows its content */
    h.e = 0;
    h.has_from = 0;
    h.has_back = 0;      /* a newer change: the cloud has decided again */
    if (!write_domain(dev, &h, bytes, len)) {
        return;   /* not applied: the cloud resends it */
    }
    dev->domains[i].head = h;
    if (!adopt) {   /* a rebase keeps the content the application has */
        dev->domains[i].fetched = false;
        dev->hooks->apply(dev->hooks->ctx, h.name, h.schema, bytes, len);
    }
    report_one(dev, i, NONE);
}

void recon_receive(recon_device_t *dev, recon_type_t type, const uint8_t *payload, size_t len)
{
    recon_span_t msg = {payload, len};
    uint64_t v, seq;
    if (!recon_cbor_check(payload, len) || !get_uint(msg, "v", &v) || v != V) {
        return;   /* not a message, or a protocol this firmware doesn't know */
    }
    /* An acknowledgement of another life is of numbers this life hasn't
     * sent: a late copy from before the storage was lost (2.3). */
    uint64_t life;
    bool this_life = get_uint(msg, "life", &life) && life == dev->counts.life;
    switch (type) {
    case RECON_FETCH:
        fetch(dev, msg);
        break;
    case RECON_CHANGE:
        change(dev, msg);
        break;
    case RECON_STATE_ACK:
        if (this_life && get_uint(msg, "seq", &seq)) {
            for (int i = 0; i < dev->count; i++) {
                if (dev->domains[i].sent == seq) {
                    dev->domains[i].sent = 0;
                }
            }
            if (dev->full == seq) {
                dev->full = 0;
            }
        }
        break;
#if RECON_AUDIT_EVENTS
    case RECON_AUDIT_ACK:
        if (this_life && get_uint(msg, "seq", &seq)) {
            audit_ack(dev, seq);
        }
        break;
#endif
    default:
        break;
    }
}

/* --- Local edits (2.8) ---------------------------------------------------------------------- */

#if RECON_LOCAL_EDITS
/* Is a licence ID UTF-8 text, as the audit sends it? The checker's
 * answer, on the ID written as a text string. */
static bool is_text(const uint8_t *s, size_t len)
{
    uint8_t buf[2 + RECON_LICENCE_ID_BYTES];
    recon_writer_t w;
    recon_w_init(&w, buf, sizeof buf);
    recon_w_bytes(&w, RECON_CBOR_TSTR, s, len);
    return w.ok && recon_cbor_check(buf, w.len);
}
#endif

recon_result_t recon_local_edit(recon_device_t *dev, const char *domain, const uint8_t *content, size_t len,
                                const uint8_t *licence, size_t licence_len, uint64_t now, int32_t reason)
{
#if !RECON_LOCAL_EDITS
    (void)dev, (void)domain, (void)content, (void)len, (void)licence, (void)licence_len, (void)now, (void)reason;
    return RECON_E_NOT_ALLOWED;   /* a device without local edits never drifts */
#else
    if (now < dev->trusted_time) {
        return RECON_E_CLOCK;
    }
    int i = find(dev, (const uint8_t *)domain, strlen(domain));
    if (i < 0) {
        return RECON_E_DOMAIN;
    }
    uint8_t id[RECON_LICENCE_ID_BYTES];
    size_t id_len = 0;
    recon_result_t why = dev->hooks->verify(dev->hooks->ctx, licence, licence_len, dev->serial, domain, now,
                                            id, sizeof id, &id_len);
    if (why != RECON_OK) {
        return why;
    }
    if (id_len > sizeof id || !is_text(id, id_len)) {
        return RECON_E_LICENCE_ID;   /* the audit couldn't send it: the cloud would refuse the batch for good */
    }
    recon_head_t h = dev->domains[i].head;
    if (!acceptable(dev, h.name, h.schema, content, len)) {
        return RECON_E_INVALID;
    }
    uint8_t before_hash[RECON_HASH_BYTES];
    memcpy(before_hash, h.hash, RECON_HASH_BYTES);
    h.len = (uint16_t)len;
    dev->hooks->hash(dev->hooks->ctx, content, len, h.hash);
    h.e++;   /* drift, even if back at the base's bytes */
    h.has_from = 0;
    h.on_trial = 0;   /* the technician's content: on site, not the cloud's to take back */
    h.edited_at = now;
#if RECON_AUDIT_EVENTS
    /* The event first, then the domain: power cut between the two leaves
     * an event newer than its domain's last edit, which the next start
     * voids. n and e say which edit this is, on which change: the first
     * edit on change n (e = 1) has the base as its content before. */
    recon_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.format = FORMAT;
    ev.seq = dev->next_seq;
    ev.domain = h.slot;
    ev.schema = h.schema;
    ev.n = h.n;
    ev.e = h.e;
    memcpy(ev.before, before_hash, RECON_HASH_BYTES);
    memcpy(ev.after, h.hash, RECON_HASH_BYTES);
    ev.at = now;
    ev.reason = RECON_REASONS ? reason : -1;
    memcpy(ev.licence, id, id_len);
    ev.licence_len = (uint8_t)id_len;
    /* Its slot's event, if not yet acknowledged, is lost: counted. */
    bool overwrites = dev->next_seq > RECON_AUDIT_EVENTS && queued(dev, dev->next_seq - RECON_AUDIT_EVENTS);
    ev.lost = dev->counts.lost + overwrites;
    if (!write_event(dev, &ev)) {
        return RECON_E_STORAGE;
    }
    dev->counts.lost = ev.lost;
    dev->next_seq++;
    dev->queued -= overwrites;
    h.edit_seq = ev.seq;
#else
    (void)reason;
#endif
    if (!write_domain(dev, &h, content, len)) {
#if RECON_AUDIT_EVENTS
        ev.is_void = 1;   /* the edit didn't happen; if this fails too, the next start voids it */
        (void)write_event(dev, &ev);
#endif
        return RECON_E_STORAGE;
    }
    dev->domains[i].head = h;
    dev->domains[i].fetched = false;
    dev->trusted_time = now;
    dev->hooks->apply(dev->hooks->ctx, h.name, h.schema, content, len);
    report_one(dev, i, NONE);
#if RECON_AUDIT_EVENTS
    if (++dev->queued == 1) {
        send_audit(dev);   /* else a batch is on its way, and its acknowledgement sends the rest */
    }
#endif
    return RECON_OK;
#endif
}
