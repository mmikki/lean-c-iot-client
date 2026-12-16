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
 * (payload[0] odd). Seeds: seeds_recon.py.
 *
 * Beyond the sanitizers, it checks what the device promises: each message
 * it sends is deterministic CBOR within a packet, each content it applies
 * is deterministic CBOR within a domain's size, each domain's stored
 * content is the one its hash names, and the device's life is never 0 and
 * outlives a restart. Each licence goes to the example verifier as well
 * (recon_psa.c), with a key of the fuzzer's own.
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
#define RECORDS (1u + RECON_MAX_DOMAINS + RECON_AUDIT_EVENTS)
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
static recon_device_t dev;
static recon_psa_licensing_t lic;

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
 * its ID; and the example verifier reads all of it, too. */
static recon_result_t verify(void *ctx, const uint8_t *licence, size_t len, const char *serial,
                             const char *domain, uint64_t now, uint8_t *id, size_t cap, size_t *id_len)
{
    size_t n = 0;
    uint8_t psa_id[8];
    (void)ctx;
    (void)recon_psa_verify(&lic, licence, len, serial, domain, now, psa_id, sizeof psa_id, &n);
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

static const recon_hooks_t hooks = {NULL,         hash,         valid, verify, send, apply, read_record,
                                    write_record, random_bytes, NULL};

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
    writes = fail_from = 0;
    sends_fail = false;
    check(recon_init(&dev, &hooks, SERIAL) == RECON_OK);
    check(recon_add_domain(&dev, "alpha", 1, alpha, sizeof alpha) == RECON_OK);
    check(recon_add_domain(&dev, "beta", 2, empty, sizeof empty) == RECON_OK);
    return true;
}

static void licensing_key(void)
{
    static bool done;
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t key;
    uint8_t point[PSA_EXPORT_PUBLIC_KEY_MAX_SIZE];
    size_t len = 0;
    if (done) {
        return;
    }
    check(psa_crypto_init() == PSA_SUCCESS);
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    check(psa_generate_key(&a, &key) == PSA_SUCCESS);
    check(psa_export_public_key(key, point, sizeof point, &len) == PSA_SUCCESS);
    check(recon_psa_licensing(&lic, point, len) == PSA_SUCCESS);
    done = true;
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
    licensing_key();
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
            recon_receive(&dev, RECON_CHANGE, p, len);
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
            check(dev.counts.life == life);
            break;
        case 10:
            writes = 0;
            fail_from = len > 0 ? p[0] % 8u : 0;
            break;
        case 11:
            sends_fail = len > 0 && (p[0] & 1);
            break;
        default:
            break;
        }
        consistent();
    }
    return 0;
}
