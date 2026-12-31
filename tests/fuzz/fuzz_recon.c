/*
 * The reconciled device (src/recon) under libFuzzer (SEC-1): what the
 * cloud sends it, and what a technician's tool gives it, are untrusted.
 * The input is a run of operations, each
 *
 *   op (1 byte), len (2 bytes, big-endian), payload (len bytes)
 *
 * op & 15:  0 a state ack, 1 an audit ack, 2 a change, 3 a fetch, 4 a
 * message of a type the cloud doesn't send (payload[0] picks it), 5 a
 * local edit ({domain, now, licence length, licence, content}), 6 connect
 * and flush, 7 disconnect, 8 the resend timer and flush, 9 a restart
 * (RAM lost, storage kept), 10 storage that refuses writes from the
 * payload[0] % 8'th on (0: none), 11 a send hook that refuses
 * (payload[0] odd), 12 storage damaged: record payload[0] % RECORDS
 * becomes the rest of the payload, or is erased if there is none, as
 * flash may hold anything after a fault; 13 storage damaged in place:
 * in record payload[0] % RECORDS, if it has one, the byte at payload[1..2]
 * (big-endian, within the record) XORed with payload[3], as a few bits
 * flipped. The device reads either at the next restart. Seeds:
 * seeds_recon.py.
 *
 * Beyond the sanitizers, it checks what the device promises: each message
 * it sends is deterministic CBOR within a packet, each content it applies
 * is deterministic CBOR within a domain's size, a change dropped as too
 * many leaves the device and its storage as they were, each domain's stored
 * content is the one its hash names, also after storage was damaged, and
 * the device's life is never 0 and outlives a restart, unless its counters
 * were damaged. Its verifier stands in for the integrator's: the
 * example one (recon_psa.c) has a target of its own, fuzz_licence, as its
 * signature check would take most of this one's time.
 */
#include <psa/crypto.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "recon_cbor.h"
#include "recon_device.h"
#include "recon_psa.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define SERIAL "SN-0001"
#define RECORDS RECON_RECORDS
#define RECORD_MAX (sizeof(recon_head_t) + RECON_DOMAIN_BYTES)

/* A promise broken: which one, then a trap for libFuzzer. */
static void fail(int line)
{
    fprintf(stderr, "fuzz_recon.c:%d: a promise broken\n", line);
    __builtin_trap();
}
#define check(ok) ((ok) ? (void)0 : fail(__LINE__))

static struct {
    bool has;
    size_t len;
    uint8_t data[RECORD_MAX];
} store[RECORDS];
static unsigned writes, fail_from;
static bool sends_fail;
static bool counters_damaged;   /* since the last start: a new life is allowed */
static bool damaged;            /* since the last start: RAM and storage may differ until it */
static recon_device_t dev;
static unsigned asked;          /* changes that may_change() was asked for */
static bool dropped;            /* the last of them was too many */
static unsigned tries;          /* writes asked for, also those refused */

static void hash(void *ctx, const uint8_t *d, size_t len, uint8_t *out)
{
    recon_psa_hash(ctx, d, len, out);
}

/* A schema the application's: 1 takes any map, 2 nothing but the empty one. */
static bool valid(void *ctx, const char *domain, uint32_t schema, const uint8_t *content, size_t len)
{
    (void)ctx, (void)domain;
    return content[0] >= 0xA0 && content[0] <= 0xBB && (schema != 2 || len == 1);
}

/* The licence's first byte stands for the verifier's verdict, the rest is
 * its ID, as an integrator's verifier might give any bytes. */
static recon_result_t verify(void *ctx, const uint8_t *licence, size_t len, const char *serial,
                             const char *domain, uint64_t now, uint8_t *id, size_t cap, size_t *id_len)
{
    (void)ctx, (void)serial, (void)domain, (void)now;
    if (len == 0) {
        return RECON_E_SIGNATURE;
    }
    if (licence[0] % 8 != 0) {
        return (recon_result_t)(licence[0] % 8 + 1);   /* RECON_E_CLOCK .. RECON_E_INVALID */
    }
    memcpy(id, licence + 1, len - 1 < cap ? len - 1 : cap);
    *id_len = len - 1;
    return RECON_OK;
}

static bool send(void *ctx, recon_type_t type, const uint8_t *payload, size_t len)
{
    (void)ctx;
    check(type == RECON_STATE || type == RECON_AUDIT || type == RECON_CONTENT);
    check(len <= RECON_MAX_PACKET && recon_cbor_check(payload, len));
    return !sends_fail;
}

static void apply(void *ctx, const char *domain, uint32_t schema, const uint8_t *content, size_t len)
{
    (void)ctx, (void)domain, (void)schema;
    check(len <= RECON_DOMAIN_BYTES && recon_cbor_check(content, len));
}

static long read_record(void *ctx, uint32_t id, size_t offset, uint8_t *buf, size_t len)
{
    (void)ctx;
    check(id < RECORDS);
    if (!store[id].has) {
        return -1;
    }
    size_t left = offset < store[id].len ? store[id].len - offset : 0;
    size_t n = len < left ? len : left;
    memcpy(buf, store[id].data + offset, n);
    return (long)n;
}

static bool write_record(void *ctx, uint32_t id, const uint8_t *head, size_t head_len, const uint8_t *body,
                         size_t body_len)
{
    (void)ctx;
    check(id < RECORDS && head_len + body_len <= RECORD_MAX);
    tries++;
    if (fail_from != 0 && ++writes >= fail_from) {
        return false;
    }
    memcpy(store[id].data, head, head_len);
    if (body_len > 0) {
        memcpy(store[id].data + head_len, body, body_len);
    }
    store[id].len = head_len + body_len;
    store[id].has = true;
    return true;
}

static void random_bytes(void *ctx, uint8_t *out, size_t len)
{
    (void)ctx;
    memset(out, 0x5A, len);
}

/* Every third change that would be stored is one too many. Nothing is
 * written, applied or answered for it: look at it in receive_change(). */
static bool may_change(void *ctx, unsigned slot, const char *domain, bool off)
{
    (void)ctx, (void)domain, (void)off;
    check(slot < RECON_MAX_DOMAINS);
    dropped = ++asked % 3 == 0;
    return !dropped;
}

static const recon_hooks_t hooks = {NULL,         hash,         valid, verify, send, apply, read_record,
                                    write_record, random_bytes, NULL,         may_change};

/* Each domain's stored content is the one its hash names. */
static void consistent(void)
{
    static uint8_t buf[RECON_DOMAIN_BYTES];
    check(dev.counts.life != 0 && dev.count <= RECON_MAX_DOMAINS);
    for (int i = 0; i < dev.count; i++) {
        const recon_head_t *h = &dev.domains[i].head;
        uint8_t h2[RECON_HASH_BYTES];
        long n = recon_read_content(&dev, h->name, buf, sizeof buf);
        check(n == (long)h->len && recon_cbor_check(buf, (size_t)n));
        hash(NULL, buf, (size_t)n, h2);
        check(memcmp(h2, h->hash, RECON_HASH_BYTES) == 0);
    }
}

static bool start(void)
{
    static const uint8_t alpha[] = {0xA1, 0x65, 'l', 'e', 'v', 'e', 'l', 0x03};
    static const uint8_t empty[] = {0xA0};
    memset(store, 0, sizeof store);
    memset(&dev, 0, sizeof dev);
    writes = fail_from = asked = 0;
    sends_fail = false;
    counters_damaged = damaged = false;
    check(recon_init(&dev, &hooks, SERIAL) == RECON_OK);
    check(recon_add_domain(&dev, "alpha", 1, alpha, sizeof alpha) == RECON_OK);
    check(recon_add_domain(&dev, "beta", 2, empty, sizeof empty) == RECON_OK);
    return true;
}


/* A change dropped as too many (CMD-4) leaves everything as it was. */
static void receive_change(const uint8_t *p, size_t len)
{
    /* Every byte, padding too: nothing at all may be written but the
     * scratch buffer. */
    static uint8_t before[sizeof dev];
    const uint8_t *now = (const uint8_t *)&dev;
    const size_t buf = offsetof(recon_device_t, buf);
    unsigned was = tries;
    memcpy(before, now, sizeof before);
    dropped = false;
    recon_receive(&dev, RECON_CHANGE, p, len);
    if (dropped) {
        memcpy(before + buf, now + buf, sizeof dev.buf);
        check(tries == was && memcmp(before, now, sizeof before) == 0);
    }
}

static void local_edit(const uint8_t *p, size_t len)
{
    if (len < 3) {
        return;
    }
    const char *domain = p[0] % 3 == 0 ? "alpha" : p[0] % 3 == 1 ? "beta" : "gamma";
    size_t licence_len = p[2] < len - 3 ? p[2] : len - 3;
    const uint8_t *content = p + 3 + licence_len;
    size_t content_len = len - 3 - licence_len;
    uint32_t edits = 0;
    for (int i = 0; i < dev.count; i++) {
        edits += dev.domains[i].head.e;
    }
    recon_result_t r = recon_local_edit(&dev, domain, content, content_len, p + 3, licence_len, p[1], -1);
    uint32_t after = 0;
    for (int i = 0; i < dev.count; i++) {
        after += dev.domains[i].head.e;
    }
    check(r == RECON_OK ? after == edits + 1 : after == edits);   /* an edit refused changes nothing */
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static bool psa_ready;
    if (!psa_ready) {
        check(psa_crypto_init() == PSA_SUCCESS);   /* SHA-256, the device's hash */
        psa_ready = true;
    }
    if (!start()) {
        return 0;
    }
    size_t at = 0;
    while (size - at >= 3) {
        uint8_t op = data[at];
        size_t len = (size_t)data[at + 1] << 8 | data[at + 2];
        at += 3;
        len = len < size - at ? len : size - at;
        const uint8_t *p = data + at;
        at += len;
        uint32_t life = dev.counts.life;
        switch (op & 15) {
        case 0:
            recon_receive(&dev, RECON_STATE_ACK, p, len);
            break;
        case 1:
            recon_receive(&dev, RECON_AUDIT_ACK, p, len);
            break;
        case 2:
            receive_change(p, len);
            break;
        case 3:
            recon_receive(&dev, RECON_FETCH, p, len);
            break;
        case 4:
            if (len > 0) {
                recon_receive(&dev, (recon_type_t)(p[0] % 7), p + 1, len - 1);
            }
            break;
        case 5:
            local_edit(p, len);
            break;
        case 6:
            recon_connect(&dev);
            (void)recon_flush(&dev);
            break;
        case 7:
            recon_disconnect(&dev);
            break;
        case 8:
            (void)recon_resend(&dev);
            (void)recon_flush(&dev);
            break;
        case 9:
            memset(&dev, 0, sizeof dev);
            if (recon_init(&dev, &hooks, SERIAL) != RECON_OK) {
                return 0;   /* storage refused: the device doesn't start, as it says */
            }
            check(counters_damaged || dev.counts.life == life);
            counters_damaged = damaged = false;
            break;
        case 10:
            writes = 0;
            fail_from = len > 0 ? p[0] % 8u : 0;
            break;
        case 11:
            sends_fail = len > 0 && (p[0] & 1);
            break;
        case 12:
            if (len > 0) {
                uint32_t id = p[0] % RECORDS;
                size_t n = len - 1 < RECORD_MAX ? len - 1 : RECORD_MAX;
                store[id].has = n > 0;
                store[id].len = n;
                memcpy(store[id].data, p + 1, n);
                counters_damaged |= id == RECON_ID_COUNTS;
                damaged = true;
            }
            break;
        case 13:
            if (len >= 4 && store[p[0] % RECORDS].has && store[p[0] % RECORDS].len > 0) {
                uint32_t id = p[0] % RECORDS;
                size_t offset = ((size_t)p[1] << 8 | p[2]) % store[id].len;
                store[id].data[offset] ^= p[3];
                counters_damaged |= id == RECON_ID_COUNTS;
                damaged = true;
            }
            break;
        default:
            break;
        }
        if (!damaged) {
            consistent();
        }
    }
    return 0;
}
