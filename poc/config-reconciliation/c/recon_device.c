/* The device's side of configuration reconciliation: device.py in C. */
#include "recon_device.h"

#include <string.h>

#include "recon_cbor.h"

#define V 1   /* the protocol's version, in every payload */
#define BLOCK 0x10000u   /* report numbers in a block */
#define NONE UINT64_MAX

/* --- Domains ---------------------------------------------------------------------- */

static int find(const recon_device_t *dev, const uint8_t *name, size_t len)
{
    for (int i = 0; i < dev->store.count; i++) {
        const recon_domain_t *d = &dev->store.domains[i];
        if (d->name_len == len && memcmp(d->name, name, len) == 0) {
            return i;
        }
    }
    return -1;
}

static int find_text(const recon_device_t *dev, recon_span_t name)
{
    return find(dev, name.p, name.len);
}

static void rehash(recon_device_t *dev, int i)
{
    const recon_domain_t *d = &dev->store.domains[i];
    dev->hooks->hash(dev->hooks->ctx, d->content, d->len, dev->hash[i]);
}

static void keep(recon_device_t *dev, int what, int index)
{
    if (dev->hooks->keep != NULL) {
        dev->hooks->keep(dev->hooks->ctx, what, index);
    }
}

/* Deterministic CBOR, no larger than a domain may be, and valid in its
 * schema. */
static bool acceptable(const recon_device_t *dev, const char *name, uint32_t schema, const uint8_t *content,
                       size_t len)
{
    return len <= RECON_DOMAIN_BYTES && recon_cbor_check(content, len)
           && dev->hooks->valid(dev->hooks->ctx, name, schema, content, len);
}

/* Text keys in CBOR's order: shorter first, then by bytes. */
static bool before(const char *a, size_t alen, const char *b, size_t blen)
{
    return alen != blen ? alen < blen : memcmp(a, b, alen) < 0;
}

/* --- Initialisation and the factory -------------------------------------------------- */

void recon_init(recon_device_t *dev, const recon_hooks_t *hooks, const char *serial, bool kept)
{
    dev->hooks = hooks;
    dev->serial = serial;
    dev->online = false;
    memset(dev->sent, 0, sizeof dev->sent);
    dev->full = 0;
    dev->count = 0;
    if (!kept) {
        memset(&dev->store, 0, sizeof dev->store);
        dev->store.report_block = 1;
#if RECON_AUDIT_EVENTS
        dev->store.next_seq = 1;
#endif
    } else {
        dev->store.report_block++;   /* a new block: the start's one write */
    }
    keep(dev, RECON_KEEP_COUNTS, 0);
    for (int i = 0; i < dev->store.count; i++) {
        rehash(dev, i);
    }
}

recon_result_t recon_add_domain(recon_device_t *dev, const char *name, uint32_t schema,
                                const uint8_t *content, size_t len)
{
    size_t nlen = strlen(name);
    recon_store_t *s = &dev->store;
    if (nlen > RECON_NAME_BYTES || find(dev, (const uint8_t *)name, nlen) >= 0) {
        return RECON_E_DOMAIN;
    }
    if (s->count >= RECON_MAX_DOMAINS) {
        return RECON_E_FULL;
    }
    if (!acceptable(dev, name, schema, content, len)) {
        return RECON_E_INVALID;
    }
    int at = s->count;
    while (at > 0 && before(name, nlen, s->domains[at - 1].name, s->domains[at - 1].name_len)) {
        at--;
    }
    /* Written in place: a record holds a whole domain, too large for a
     * small device's stack. */
    memmove(&s->domains[at + 1], &s->domains[at], (size_t)(s->count - at) * sizeof s->domains[0]);
    memmove(&dev->hash[at + 1], &dev->hash[at], (size_t)(s->count - at) * sizeof dev->hash[0]);
    memmove(&dev->sent[at + 1], &dev->sent[at], (size_t)(s->count - at) * sizeof dev->sent[0]);
#if RECON_AUDIT_EVENTS
    for (int k = 0; k < s->audit_count; k++) {
        recon_event_t *ev = &s->audit[(s->audit_first + k) % RECON_AUDIT_EVENTS];
        if (ev->domain >= at) {
            ev->domain++;
        }
    }
#endif
    recon_domain_t *d = &s->domains[at];
    memset(d, 0, sizeof *d);
    memcpy(d->name, name, nlen);
    d->name_len = (uint8_t)nlen;
    d->schema = schema;
    memcpy(d->content, content, len);
    d->len = (uint16_t)len;
    s->count++;
    dev->sent[at] = 0;
    rehash(dev, at);
    keep(dev, RECON_KEEP_DOMAIN, at);
    return RECON_OK;
}

recon_result_t recon_update_schema(recon_device_t *dev, const char *name, uint32_t schema)
{
    int i = find(dev, (const uint8_t *)name, strlen(name));
    if (i < 0) {
        return RECON_E_DOMAIN;
    }
    recon_domain_t *d = &dev->store.domains[i];
    if (d->schema == schema) {
        return RECON_OK;
    }
    /* The counts stay: the cloud converts its record of change n, and with
     * "from" what it has of the content (2.7). The message buffer is free
     * between messages, so the conversion is written there. */
    long len = dev->hooks->convert(dev->hooks->ctx, d->name, d->schema, schema, d->content, d->len,
                                   dev->buf, RECON_DOMAIN_BYTES);
    if (len < 0) {
        return RECON_E_INVALID;
    }
    d->from_schema = d->schema;
    memcpy(d->from_hash, dev->hash[i], RECON_HASH_BYTES);
    d->has_from = true;
    memcpy(d->content, dev->buf, (size_t)len);
    d->len = (uint16_t)len;
    d->schema = schema;
    rehash(dev, i);
    keep(dev, RECON_KEEP_DOMAIN, i);
    return RECON_OK;
}

/* --- Reports ------------------------------------------------------------------------ */

/* One domain's entry: e, n, from, schema, content, in CBOR's key order. */
static void entry(recon_writer_t *w, const recon_device_t *dev, int i)
{
    const recon_domain_t *d = &dev->store.domains[i];
    recon_w_head(w, 5, d->has_from ? 5 : 4);
    recon_w_text(w, "e");
    recon_w_uint(w, d->e);
    recon_w_text(w, "n");
    recon_w_uint(w, d->n);
    if (d->has_from) {
        recon_w_text(w, "from");
        recon_w_head(w, 5, 2);
        recon_w_text(w, "schema");
        recon_w_uint(w, d->from_schema);
        recon_w_text(w, "content");
        recon_w_bytes(w, RECON_CBOR_BSTR, d->from_hash, RECON_HASH_BYTES);
    }
    recon_w_text(w, "schema");
    recon_w_uint(w, d->schema);
    recon_w_text(w, "content");
    recon_w_bytes(w, RECON_CBOR_BSTR, dev->hash[i], RECON_HASH_BYTES);
}

static void send(recon_device_t *dev, recon_type_t type, const recon_writer_t *w)
{
    if (w->ok) {
        dev->hooks->send(dev->hooks->ctx, type, w->buf, w->len);
    }
}

/* A report's number, rising across restarts, so the cloud can tell a late
 * copy of an old report from a new one. */
static uint64_t next_report(recon_device_t *dev)
{
    if (++dev->count == BLOCK) {
        dev->store.report_block++;   /* the count ran out: a new block */
        keep(dev, RECON_KEEP_COUNTS, 0);
        dev->count = 1;
    }
    return (uint64_t)dev->store.report_block * BLOCK + dev->count;
}

/* A report of the domains marked in want as they are now, or of all with
 * full; with rejected, the number of a change the device refused for
 * itself. */
static void report(recon_device_t *dev, const bool *want, bool full, uint64_t rejected)
{
    if (!dev->online) {
        return;
    }
    recon_store_t *s = &dev->store;
    uint64_t seq = next_report(dev);
    int count = 0;
    for (int i = 0; i < s->count; i++) {
        count += full || want[i];
    }
    recon_writer_t w;
    recon_w_init(&w, dev->buf, sizeof dev->buf);
    recon_w_head(&w, 5, 3 + full + (rejected != NONE));   /* v, seq, full, domains, rejected */
    recon_w_text(&w, "v");
    recon_w_uint(&w, V);
    recon_w_text(&w, "seq");
    recon_w_uint(&w, seq);
    if (full) {
        recon_w_text(&w, "full");
        recon_w_bool(&w, true);
    }
    recon_w_text(&w, "domains");
    recon_w_head(&w, 5, (uint64_t)count);
    for (int i = 0; i < s->count; i++) {
        if (full || want[i]) {
            recon_w_bytes(&w, RECON_CBOR_TSTR, (const uint8_t *)s->domains[i].name, s->domains[i].name_len);
            entry(&w, dev, i);
            dev->sent[i] = seq;   /* until acknowledged: a newer report of it replaces this one */
        }
    }
    if (rejected != NONE) {
        recon_w_text(&w, "rejected");
        recon_w_uint(&w, rejected);
    }
    if (full) {
        dev->full = seq;
    }
    send(dev, RECON_STATE, &w);
}

static void report_one(recon_device_t *dev, int i, uint64_t rejected)
{
    bool want[RECON_MAX_DOMAINS] = {false};
    want[i] = true;
    report(dev, want, false, rejected);
}

/* --- The audit ------------------------------------------------------------------------ */

#if RECON_AUDIT_EVENTS
static recon_event_t *event_at(recon_device_t *dev, int k)
{
    return &dev->store.audit[(dev->store.audit_first + k) % RECON_AUDIT_EVENTS];
}

/* An event: e, n, at, seq, after, before, domain, reason, schema,
 * licence, in CBOR's key order. */
static void event(recon_writer_t *w, const recon_device_t *dev, const recon_event_t *ev)
{
    const recon_domain_t *d = &dev->store.domains[ev->domain];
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
    recon_w_bytes(w, RECON_CBOR_TSTR, (const uint8_t *)d->name, d->name_len);
    if (ev->reason >= 0) {
        recon_w_text(w, "reason");
        recon_w_uint(w, (uint64_t)ev->reason);
    }
    recon_w_text(w, "schema");
    recon_w_uint(w, ev->schema);
    recon_w_text(w, "licence");
    recon_w_bytes(w, RECON_CBOR_TSTR, ev->licence, ev->licence_len);
}

/* The audit's head: v, lost, events, with an array of count. */
static void audit_head(recon_writer_t *w, const recon_device_t *dev, int count)
{
    recon_w_head(w, 5, 3);
    recon_w_text(w, "v");
    recon_w_uint(w, V);
    recon_w_text(w, "lost");
    recon_w_uint(w, dev->store.lost);
    recon_w_text(w, "events");
    recon_w_head(w, 4, (uint64_t)count);
}

/* The oldest events that fit one packet, with the count of those lost;
 * the next ones once these are acknowledged (2.3). */
static void send_audit(recon_device_t *dev)
{
    recon_store_t *s = &dev->store;
    if (!dev->online || (s->audit_count == 0 && s->lost == 0)) {
        return;
    }
    size_t events = 0;
    int count = 0;
    while (count < s->audit_count) {
        recon_writer_t c;
        recon_w_init(&c, NULL, 0);
        event(&c, dev, event_at(dev, count));
        recon_writer_t h;
        recon_w_init(&h, NULL, 0);
        audit_head(&h, dev, count + 1);
        if (count > 0 && h.len + events + c.len > RECON_MAX_PACKET) {
            break;
        }
        events += c.len;
        count++;
    }
    recon_writer_t w;
    recon_w_init(&w, dev->buf, sizeof dev->buf);
    audit_head(&w, dev, count);
    for (int k = 0; k < count; k++) {
        event(&w, dev, event_at(dev, k));
    }
    send(dev, RECON_AUDIT, &w);
}
#endif

/* --- The connection --------------------------------------------------------------------- */

void recon_connect(recon_device_t *dev)
{
    dev->online = true;
    report(dev, NULL, true, NONE);
#if RECON_AUDIT_EVENTS
    send_audit(dev);
#endif
}

void recon_disconnect(recon_device_t *dev)
{
    dev->online = false;
}

bool recon_resend(recon_device_t *dev)
{
    if (!dev->online) {
        return false;
    }
    bool sent = false;
    if (dev->full != 0) {
        report(dev, NULL, true, NONE);
        sent = true;
    } else {
        bool want[RECON_MAX_DOMAINS] = {false};
        for (int i = 0; i < dev->store.count; i++) {
            want[i] = dev->sent[i] != 0;
            sent = sent || want[i];
        }
        if (sent) {
            /* What the domains have now, numbered anew: the latest state is
             * all that matters, so no copy of an older report is kept. */
            report(dev, want, false, NONE);
        }
    }
#if RECON_AUDIT_EVENTS
    if (dev->store.audit_count > 0) {
        send_audit(dev);
        sent = true;
    }
#endif
    return sent;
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
    if (hash.len != RECON_HASH_BYTES || memcmp(hash.p, dev->hash[i], RECON_HASH_BYTES) != 0) {
        /* The cloud's view is old: a newer report of this domain was lost.
         * Its current state answers. */
        report_one(dev, i, NONE);
        return;
    }
    const recon_domain_t *d = &dev->store.domains[i];
    recon_writer_t w;
    recon_w_init(&w, dev->buf, sizeof dev->buf);
    recon_w_head(&w, 5, 4);   /* v, domain, schema, content */
    recon_w_text(&w, "v");
    recon_w_uint(&w, V);
    recon_w_text(&w, "domain");
    recon_w_bytes(&w, RECON_CBOR_TSTR, (const uint8_t *)d->name, d->name_len);
    recon_w_text(&w, "schema");
    recon_w_uint(&w, d->schema);
    recon_w_text(&w, "content");
    recon_w_bytes(&w, RECON_CBOR_BSTR, d->content, d->len);
    send(dev, RECON_CONTENT, &w);
}

/* A change, identified by its domain and n. The report that follows is
 * its answer; only a change refused for itself says so, with rejected. */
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
    recon_domain_t *d = &dev->store.domains[i];
    if (d->n == n) {
        report_one(dev, i, NONE);   /* a resent copy of a change applied: answered again */
        return;
    }
    /* The state the change was made for, by the two writers' counts: the
     * device never decides (2.5). */
    if (schema != d->schema || en != d->n || ee != d->e) {
        report_one(dev, i, NONE);
        return;
    }
    if (get_bytes(msg, "rebase", RECON_CBOR_BSTR, &rebase)) {
        /* Adopting the device's own content: only its hash comes (2.6). */
        if (rebase.len != RECON_HASH_BYTES || memcmp(rebase.p, dev->hash[i], RECON_HASH_BYTES) != 0) {
            report_one(dev, i, n);
            return;
        }
    } else if (get_bytes(msg, "content", RECON_CBOR_BSTR, &content)
               && acceptable(dev, d->name, d->schema, content.p, content.len)) {
        memcpy(d->content, content.p, content.len);
        d->len = (uint16_t)content.len;
        rehash(dev, i);
    } else {
        report_one(dev, i, n);
        return;
    }
    d->n = (uint32_t)n;   /* the newest change applied: the cloud knows its content */
    d->e = 0;
    d->has_from = false;
    keep(dev, RECON_KEEP_DOMAIN, i);   /* content, n and e at once */
    report_one(dev, i, NONE);
}

void recon_receive(recon_device_t *dev, recon_type_t type, const uint8_t *payload, size_t len)
{
    recon_span_t msg = {payload, len};
    uint64_t v, seq;
    if (!recon_cbor_check(payload, len) || !get_uint(msg, "v", &v) || v != V) {
        return;   /* not a message, or a protocol this firmware doesn't know */
    }
    switch (type) {
    case RECON_FETCH:
        fetch(dev, msg);
        break;
    case RECON_CHANGE:
        change(dev, msg);
        break;
    case RECON_STATE_ACK:
        if (get_uint(msg, "seq", &seq)) {
            for (int i = 0; i < dev->store.count; i++) {
                if (dev->sent[i] == seq) {
                    dev->sent[i] = 0;
                }
            }
            if (dev->full == seq) {
                dev->full = 0;
            }
        }
        break;
#if RECON_AUDIT_EVENTS
    case RECON_AUDIT_ACK:
        if (get_uint(msg, "seq", &seq)) {
            recon_store_t *s = &dev->store;
            int dropped = 0;
            while (s->audit_count > 0 && event_at(dev, 0)->seq <= seq) {
                s->audit_first = (uint16_t)((s->audit_first + 1) % RECON_AUDIT_EVENTS);
                s->audit_count--;
                dropped++;
            }
            if (dropped > 0) {
                keep(dev, RECON_KEEP_AUDIT, 0);
                if (s->audit_count > 0) {
                    send_audit(dev);   /* the next batch */
                }
            }
        }
        break;
#endif
    default:
        break;
    }
}

/* --- Local edits (2.8) ---------------------------------------------------------------------- */

recon_result_t recon_local_edit(recon_device_t *dev, const char *domain, const uint8_t *content, size_t len,
                                const uint8_t *licence, size_t licence_len, uint64_t now, int32_t reason)
{
#if !RECON_LOCAL_EDITS
    (void)dev, (void)domain, (void)content, (void)len, (void)licence, (void)licence_len, (void)now, (void)reason;
    return RECON_E_NOT_ALLOWED;   /* a device without local edits never drifts */
#else
    recon_store_t *s = &dev->store;
    if (now < s->trusted_time) {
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
    if (id_len > sizeof id) {
        return RECON_E_LICENCE_ID;
    }
    recon_domain_t *d = &s->domains[i];
    if (!acceptable(dev, d->name, d->schema, content, len)) {
        return RECON_E_INVALID;
    }
    s->trusted_time = now;
#if RECON_AUDIT_EVENTS
    recon_event_t ev;
    memset(&ev, 0, sizeof ev);
    memcpy(ev.before, dev->hash[i], RECON_HASH_BYTES);
#endif
    memcpy(d->content, content, len);
    d->len = (uint16_t)len;
    d->e++;   /* drift, even if back at the base's bytes */
    d->has_from = false;
    rehash(dev, i);
    keep(dev, RECON_KEEP_DOMAIN, i);
#if RECON_AUDIT_EVENTS
    /* n and e say which edit this is, on which change: the first edit on
     * change n (e = 1) has the base as its content before. */
    ev.seq = s->next_seq++;
    ev.domain = (uint8_t)i;
    ev.schema = d->schema;
    ev.n = d->n;
    ev.e = d->e;
    memcpy(ev.after, dev->hash[i], RECON_HASH_BYTES);
    ev.at = now;
    ev.reason = RECON_REASONS ? reason : -1;
    memcpy(ev.licence, id, id_len);
    ev.licence_len = (uint8_t)id_len;
    if (s->audit_count == RECON_AUDIT_EVENTS) {
        s->audit_first = (uint16_t)((s->audit_first + 1) % RECON_AUDIT_EVENTS);
        s->audit_count--;
        s->lost++;
    }
    *event_at(dev, s->audit_count) = ev;
    s->audit_count++;
    keep(dev, RECON_KEEP_AUDIT, 0);
#else
    (void)reason;
#endif
    report_one(dev, i, NONE);
#if RECON_AUDIT_EVENTS
    if (s->audit_count == 1) {
        send_audit(dev);   /* else a batch is on its way, and its acknowledgement sends the rest */
    }
#endif
    return RECON_OK;
#endif
}
