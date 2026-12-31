/* The device's side of configuration reconciliation, on its own
 * (src/recon/recon_device.c; docs/config-reconciliation.md): fake hooks
 * over storage in RAM that can refuse a write, a send that can refuse, and
 * the application's and the verifier's answers as each test sets them.
 * test_recon.c tests it inside the client; the PoC's suite
 * (poc/config-reconciliation, RECON_DEVICE=c) runs it against the cloud
 * with faults. Here, each of its paths, with the client's build settings. */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "recon_cbor.h"
#include "recon_device.h"
#include "unity.h"

#define SERIAL "SN-0001"
#define RECORDS RECON_RECORDS
#define RECORD_MAX (sizeof(recon_head_t) + RECON_DOMAIN_BYTES)
#define SENT_MAX 64

/* --- The hooks ------------------------------------------------------------------------------ */

static struct {
    uint8_t data[RECORD_MAX];
    size_t len;
    bool has;
} store[RECORDS];
static unsigned writes;          /* writes asked for */
static unsigned fail_from;       /* this write and later ones fail; 0: none */
static unsigned fail_only;       /* only this write fails; 0: none */

static struct {
    recon_type_t type;
    uint8_t p[RECON_MAX_PACKET];
    size_t len;
} sent[SENT_MAX];
static int n_sent;
static bool sends_fail;

static bool invalid;             /* the application's answer */
static unsigned applied;
static recon_result_t verdict;   /* the verifier's */
static size_t licence_id_len;
static uint8_t licence_id_byte;   /* each of the ID's bytes */
static uint8_t life_bytes[4];
static unsigned rejected_calls;
static bool rejected_too_large;

static bool none_left;           /* no change is left: the module's answer (CMD-4) */
static unsigned asked;           /* changes it was asked for */
static unsigned asked_slot;      /* the last one's */
static char asked_domain[RECON_NAME_BYTES + 1];
static bool asked_off;

static recon_device_t dev;

static void hash(void *ctx, const uint8_t *data, size_t len, uint8_t *out)
{
    (void)ctx;
    for (size_t k = 0; k < RECON_HASH_BYTES; k++) {
        uint32_t x = 0x811c9dc5u + (uint32_t)k;
        for (size_t i = 0; i < len; i++) {
            x = (x ^ data[i]) * 0x01000193u;
        }
        out[k] = (uint8_t)(x >> 8);
    }
}

static bool valid(void *ctx, const char *domain, uint32_t schema, const uint8_t *content, size_t len)
{
    (void)ctx, (void)domain, (void)schema, (void)content, (void)len;
    return !invalid;
}

static recon_result_t verify(void *ctx, const uint8_t *licence, size_t len, const char *serial,
                             const char *domain, uint64_t now, uint8_t *id, size_t cap, size_t *id_len)
{
    (void)ctx, (void)licence, (void)len, (void)serial, (void)domain, (void)now;
    memset(id, licence_id_byte, cap < licence_id_len ? cap : licence_id_len);
    *id_len = licence_id_len;
    return verdict;
}

static bool send(void *ctx, recon_type_t type, const uint8_t *payload, size_t len)
{
    (void)ctx;
    if (sends_fail) {
        return false;
    }
    TEST_ASSERT_TRUE(n_sent < SENT_MAX);
    TEST_ASSERT_TRUE(recon_cbor_check(payload, len));
    sent[n_sent].type = type;
    memcpy(sent[n_sent].p, payload, len);
    sent[n_sent].len = len;
    n_sent++;
    return true;
}

static void apply(void *ctx, const char *domain, uint32_t schema, const uint8_t *content, size_t len)
{
    (void)ctx, (void)domain, (void)schema, (void)content, (void)len;
    applied++;
}

static long read_record(void *ctx, uint32_t id, size_t offset, uint8_t *buf, size_t len)
{
    (void)ctx;
    if (id >= RECORDS) {
        TEST_FAIL_MESSAGE("record id out of range");
        return -1;
    }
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
    writes++;
    if ((fail_from != 0 && writes >= fail_from) || writes == fail_only) {
        return false;
    }
    if (id >= RECORDS || head_len + body_len > RECORD_MAX) {
        TEST_FAIL_MESSAGE("record out of range");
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
    TEST_ASSERT_EQUAL_size_t(sizeof(life_bytes), len);
    memcpy(out, life_bytes, len);
}

static void rejected(void *ctx, const char *domain, uint32_t schema, size_t len, bool too_large)
{
    (void)ctx, (void)domain, (void)schema, (void)len;
    rejected_calls++;
    rejected_too_large = too_large;
}

static bool may_change(void *ctx, unsigned slot, const char *domain, bool off)
{
    (void)ctx;
    asked++;
    asked_slot = slot;
    (void)snprintf(asked_domain, sizeof(asked_domain), "%s", domain);
    asked_off = off;
    return !none_left;
}

static const recon_hooks_t hooks = {
    NULL, hash, valid, verify, send, apply, read_record, write_record, random_bytes, rejected, may_change,
};

/* --- Contents and the cloud's messages ------------------------------------------------------ */

static const uint8_t empty[] = { 0xa0 };
static const uint8_t level3[] = { 0xa1, 0x65, 'l', 'e', 'v', 'e', 'l', 0x03 };   /* {"level": 3} */
static const uint8_t level5[] = { 0xa1, 0x65, 'l', 'e', 'v', 'e', 'l', 0x05 };   /* {"level": 5} */

void setUp(void)
{
    memset(store, 0, sizeof(store));
    memset(&dev, 0, sizeof(dev));
    writes = fail_from = fail_only = 0;
    n_sent = 0;
    sends_fail = invalid = false;
    applied = rejected_calls = asked = 0;
    none_left = asked_off = false;
    rejected_too_large = false;
    verdict = RECON_OK;
    licence_id_len = 5;
    licence_id_byte = 'L';
    life_bytes[0] = 0x44, life_bytes[1] = 0x33, life_bytes[2] = 0x22, life_bytes[3] = 0x11;
}

void tearDown(void)
{
}

/* A start: storage as it is, and the domains a new device's firmware has. */
static void start(void)
{
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_init(&dev, &hooks, SERIAL));
    if (dev.count == 0) {
        TEST_ASSERT_EQUAL_INT(RECON_OK, recon_add_domain(&dev, "alpha", 1, level3, sizeof(level3)));
        TEST_ASSERT_EQUAL_INT(RECON_OK, recon_add_domain(&dev, "beta", 1, empty, sizeof(empty)));
    }
}

/* RAM gone, storage kept. */
static void restart(void)
{
    memset(&dev, 0, sizeof(dev));
    n_sent = 0;
    start();
}

/* A domain's header, as RAM has it. */
static const recon_head_t *head_of(const char *name)
{
    for (int i = 0; i < dev.count; i++) {
        if (strcmp(dev.domains[i].head.name, name) == 0) {
            return &dev.domains[i].head;
        }
    }
    TEST_FAIL_MESSAGE(name);
    return NULL;
}

static recon_span_t msg(int i)
{
    TEST_ASSERT_TRUE(i < n_sent);
    recon_span_t s = { sent[i].p, sent[i].len };
    return s;
}

static uint64_t get_uint(recon_span_t map, const char *key)
{
    recon_span_t v;
    uint64_t n = 0;
    TEST_ASSERT_TRUE(recon_cbor_get(map, key, &v));
    TEST_ASSERT_TRUE(recon_cbor_uint(v, &n));
    return n;
}

static bool has(recon_span_t map, const char *key)
{
    recon_span_t v;
    return recon_cbor_get(map, key, &v);
}

static recon_span_t entry(recon_span_t report, const char *domain)
{
    recon_span_t domains, e;
    TEST_ASSERT_TRUE(recon_cbor_get(report, "domains", &domains));
    TEST_ASSERT_TRUE(recon_cbor_get(domains, domain, &e));
    return e;
}

/* Connected, the full report sent and acknowledged. */
static void online(void)
{
    recon_connect(&dev);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(1, n_sent);
    TEST_ASSERT_EQUAL_INT(RECON_STATE, sent[0].type);
    recon_span_t report = msg(0);
    TEST_ASSERT_TRUE(has(report, "full"));
    uint8_t buf[32];
    recon_writer_t w;
    recon_w_init(&w, buf, sizeof(buf));
    recon_w_head(&w, 5, 3);
    recon_w_text(&w, "v");
    recon_w_uint(&w, 1);
    recon_w_text(&w, "seq");
    recon_w_uint(&w, get_uint(report, "seq"));
    recon_w_text(&w, "life");
    recon_w_uint(&w, dev.counts.life);
    recon_receive(&dev, RECON_STATE_ACK, w.buf, w.len);
    n_sent = 0;
}

static void ack(recon_type_t type, uint64_t seq)
{
    uint8_t buf[32];
    recon_writer_t w;
    recon_w_init(&w, buf, sizeof(buf));
    recon_w_head(&w, 5, 3);
    recon_w_text(&w, "v");
    recon_w_uint(&w, 1);
    recon_w_text(&w, "seq");
    recon_w_uint(&w, seq);
    recon_w_text(&w, "life");
    recon_w_uint(&w, dev.counts.life);
    recon_receive(&dev, type, w.buf, w.len);
}

/* A change of domain, numbered n, for the counts (en, ee): with content,
 * or with rebase a content's hash, or neither. */
static void change_to(const char *domain, uint64_t n, uint64_t en, uint64_t ee, uint64_t schema,
                      const uint8_t *content, size_t len, const uint8_t *rebase)
{
    uint8_t buf[RECON_MAX_PACKET];
    recon_writer_t w;
    recon_w_init(&w, buf, sizeof(buf));
    recon_w_head(&w, 5, (content != NULL || rebase != NULL) ? 6U : 5U);   /* n, v, domain, expect, schema, then */
    recon_w_text(&w, "n");
    recon_w_uint(&w, n);
    recon_w_text(&w, "v");
    recon_w_uint(&w, 1);
    recon_w_text(&w, "domain");
    recon_w_text(&w, domain);
    recon_w_text(&w, "expect");
    recon_w_head(&w, 4, 2);
    recon_w_uint(&w, en);
    recon_w_uint(&w, ee);
    if (rebase != NULL) {
        recon_w_text(&w, "rebase");
        recon_w_bytes(&w, RECON_CBOR_BSTR, rebase, RECON_HASH_BYTES);
    }
    recon_w_text(&w, "schema");
    recon_w_uint(&w, schema);
    if (content != NULL) {
        recon_w_text(&w, "content");
        recon_w_bytes(&w, RECON_CBOR_BSTR, content, len);
    }
    TEST_ASSERT_TRUE(w.ok);
    recon_receive(&dev, RECON_CHANGE, w.buf, w.len);
}

static void change(uint64_t n, uint64_t en, uint64_t ee, const uint8_t *content, size_t len)
{
    change_to("alpha", n, en, ee, 1, content, len, NULL);
}

static void fetch(const char *domain, const uint8_t *hash_of)
{
    uint8_t buf[64];
    recon_writer_t w;
    recon_w_init(&w, buf, sizeof(buf));
    recon_w_head(&w, 5, 3);
    recon_w_text(&w, "v");
    recon_w_uint(&w, 1);
    recon_w_text(&w, "hash");
    recon_w_bytes(&w, RECON_CBOR_BSTR, hash_of, RECON_HASH_BYTES);
    recon_w_text(&w, "domain");
    recon_w_text(&w, domain);
    recon_receive(&dev, RECON_FETCH, w.buf, w.len);
}

static recon_result_t edit(const uint8_t *content, size_t len, uint64_t now)
{
    return recon_local_edit(&dev, "alpha", content, len, (const uint8_t *)"ok", 2, now, 3);
}

/* --- Starting and the factory --------------------------------------------------------------- */

static void test_a_new_device_takes_a_life_never_0_and_keeps_it(void)
{
    start();
    TEST_ASSERT_EQUAL_HEX32(0x11223344u, dev.counts.life);
    restart();
    TEST_ASSERT_EQUAL_HEX32(0x11223344u, dev.counts.life);

    setUp();
    memset(life_bytes, 0, sizeof(life_bytes));   /* a random source that gave nothing */
    start();
    TEST_ASSERT_EQUAL_UINT32(1, dev.counts.life);
}

static void test_a_start_whose_counters_cant_be_written_fails(void)
{
    fail_from = 1;
    TEST_ASSERT_EQUAL_INT(RECON_E_STORAGE, recon_init(&dev, &hooks, SERIAL));
}

static void test_a_start_that_storage_refuses_still_reads_what_it_has(void)
{
    uint8_t buf[sizeof(level3)];

    start();
    uint32_t life = dev.counts.life;
    memset(&dev, 0, sizeof(dev));
    fail_from = writes + 1;
    TEST_ASSERT_EQUAL_INT(RECON_E_STORAGE, recon_init(&dev, &hooks, SERIAL));
    TEST_ASSERT_EQUAL_UINT8(2, dev.count);
    TEST_ASSERT_EQUAL_INT((long)sizeof(level3), recon_read_content(&dev, "alpha", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_MEMORY(level3, buf, sizeof(level3));

    fail_from = 0;   /* the same start again, taken now */
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_init(&dev, &hooks, SERIAL));
    TEST_ASSERT_EQUAL_HEX32(life, dev.counts.life);
    TEST_ASSERT_EQUAL_UINT32(2, dev.counts.report_block);
}

static void test_adding_a_domain_refuses_a_bad_name_a_second_one_too_many_and_bad_content(void)
{
    static const uint8_t not_cbor[] = { 0x18 };
    char name[8];

    start();
    TEST_ASSERT_EQUAL_INT(RECON_E_DOMAIN, recon_add_domain(&dev, "a-name-too-long-x", 1, empty, 1));
    TEST_ASSERT_EQUAL_INT(RECON_E_DOMAIN, recon_add_domain(&dev, "alpha", 1, empty, 1));
    TEST_ASSERT_EQUAL_INT(RECON_E_INVALID, recon_add_domain(&dev, "gamma", 1, not_cbor, sizeof(not_cbor)));
    TEST_ASSERT_EQUAL_UINT(1, rejected_calls);
    TEST_ASSERT_FALSE(rejected_too_large);
    invalid = true;
    TEST_ASSERT_EQUAL_INT(RECON_E_INVALID, recon_add_domain(&dev, "gamma", 1, empty, 1));
    invalid = false;
    fail_only = writes + 1;
    TEST_ASSERT_EQUAL_INT(RECON_E_STORAGE, recon_add_domain(&dev, "gamma", 1, empty, 1));
    for (int i = dev.count; i < RECON_MAX_DOMAINS; i++) {
        name[0] = 'd';
        name[1] = (char)('a' + i);
        name[2] = '\0';
        TEST_ASSERT_EQUAL_INT(RECON_OK, recon_add_domain(&dev, name, 1, empty, 1));
    }
    TEST_ASSERT_EQUAL_INT(RECON_E_FULL, recon_add_domain(&dev, "gamma", 1, empty, 1));
}

static void test_reading_a_content_needs_its_domain_and_the_room_for_it(void)
{
    uint8_t buf[sizeof(level3)];

    start();
    TEST_ASSERT_EQUAL_INT((long)sizeof(level3), recon_read_content(&dev, "alpha", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_MEMORY(level3, buf, sizeof(level3));
    TEST_ASSERT_EQUAL_INT(-1, recon_read_content(&dev, "alpha", buf, sizeof(level3) - 1));
    TEST_ASSERT_EQUAL_INT(-1, recon_read_content(&dev, "gamma", buf, sizeof(buf)));
}

static void test_a_firmware_update_converts_a_domain_and_reports_where_it_came_from(void)
{
    static const uint8_t not_cbor[] = { 0xff };
    uint8_t before[RECON_HASH_BYTES];

    start();
    hash(NULL, level3, sizeof(level3), before);
    TEST_ASSERT_EQUAL_INT(RECON_E_DOMAIN, recon_update_schema(&dev, "gamma", 2, empty, 1));
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_update_schema(&dev, "alpha", 1, empty, 1));   /* already */
    TEST_ASSERT_EQUAL_INT(RECON_E_INVALID, recon_update_schema(&dev, "alpha", 2, not_cbor, 1));
    fail_only = writes + 1;
    TEST_ASSERT_EQUAL_INT(RECON_E_STORAGE, recon_update_schema(&dev, "alpha", 2, level5, sizeof(level5)));
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_update_schema(&dev, "alpha", 2, level5, sizeof(level5)));

    recon_connect(&dev);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    recon_span_t e = entry(msg(0), "alpha"), from, v, h;
    TEST_ASSERT_EQUAL_UINT64(2, get_uint(e, "schema"));
    TEST_ASSERT_TRUE(recon_cbor_get(e, "from", &from));
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(from, "schema"));
    TEST_ASSERT_TRUE(recon_cbor_get(from, "content", &v));
    TEST_ASSERT_TRUE(recon_cbor_bytes(v, RECON_CBOR_BSTR, &h));
    TEST_ASSERT_EQUAL_MEMORY(before, h.p, RECON_HASH_BYTES);
}

/* --- Reports -------------------------------------------------------------------------------- */

static void test_a_block_that_runs_out_takes_the_next_and_writes_it(void)
{
    start();
    uint32_t block = dev.counts.report_block;
    dev.in_block = 0xFFFFu;   /* the block's last number was the last report's */
    recon_connect(&dev);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_UINT64((uint64_t)(block + 1U) * 0x10000u + 1U, get_uint(msg(0), "seq"));
    restart();
    TEST_ASSERT_EQUAL_UINT32(block + 2U, dev.counts.report_block);   /* written: the next start takes the next */
}

static void test_what_cant_be_sent_now_stays_owed(void)
{
    uint8_t h[RECON_HASH_BYTES];

    start();
    sends_fail = true;
    recon_connect(&dev);
    TEST_ASSERT_FALSE(recon_flush(&dev));   /* the full report */
    sends_fail = false;
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_TRUE(has(msg(0), "full"));
    ack(RECON_STATE_ACK, get_uint(msg(0), "seq"));
    n_sent = 0;

    invalid = true;
    change(1, 0, 0, level5, sizeof(level5));   /* rejected: owed with its number */
    invalid = false;
    sends_fail = true;
    TEST_ASSERT_FALSE(recon_flush(&dev));
    sends_fail = false;
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(msg(0), "rejected"));

    change(1, 0, 0, level5, sizeof(level5));   /* applied: its domain's report owed */
    sends_fail = true;
    TEST_ASSERT_FALSE(recon_flush(&dev));
    sends_fail = false;
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(msg(1), "alpha"), "n"));

    hash(NULL, level5, sizeof(level5), h);
    fetch("alpha", h);
    sends_fail = true;
    TEST_ASSERT_FALSE(recon_flush(&dev));
    sends_fail = false;
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(RECON_CONTENT, sent[n_sent - 1].type);

    TEST_ASSERT_EQUAL_INT(RECON_OK, edit(level3, sizeof(level3), 100));
    sends_fail = true;
    TEST_ASSERT_FALSE(recon_flush(&dev));
    sends_fail = false;
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(RECON_AUDIT, sent[n_sent - 1].type);
}

static void test_offline_nothing_is_sent_and_a_connection_s_owings_end_with_it(void)
{
    start();
    TEST_ASSERT_TRUE(recon_flush(&dev));   /* offline: nothing to do */
    TEST_ASSERT_FALSE(recon_resend(&dev));
    change(1, 0, 0, level5, sizeof(level5));   /* applied offline: the next full report has it */
    TEST_ASSERT_EQUAL_UINT(1, applied);
    TEST_ASSERT_EQUAL_INT(0, n_sent);

    recon_connect(&dev);
    change(2, 1, 0, level3, sizeof(level3));   /* owed, with the full report */
    recon_disconnect(&dev);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(0, n_sent);
    recon_connect(&dev);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(1, n_sent);
    TEST_ASSERT_TRUE(has(msg(0), "full"));
    TEST_ASSERT_EQUAL_UINT64(2, get_uint(entry(msg(0), "alpha"), "n"));
}

static void test_the_resend_timer_sends_what_the_domains_have_now_and_the_audit(void)
{
    start();
    online();
    TEST_ASSERT_FALSE(recon_resend(&dev));   /* all acknowledged */
    change(1, 0, 0, level5, sizeof(level5));
    TEST_ASSERT_TRUE(recon_flush(&dev));
    uint64_t first = get_uint(msg(0), "seq");
    TEST_ASSERT_TRUE(recon_resend(&dev));
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_TRUE(get_uint(msg(1), "seq") > first);
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(msg(1), "alpha"), "n"));
    ack(RECON_STATE_ACK, first);   /* an older one's acknowledgement clears nothing */
    TEST_ASSERT_TRUE(recon_resend(&dev));
    TEST_ASSERT_TRUE(recon_flush(&dev));
    ack(RECON_STATE_ACK, get_uint(msg(2), "seq"));
    TEST_ASSERT_FALSE(recon_resend(&dev));

    TEST_ASSERT_EQUAL_INT(RECON_OK, edit(level3, sizeof(level3), 100));
    TEST_ASSERT_TRUE(recon_flush(&dev));
    n_sent = 0;
    TEST_ASSERT_TRUE(recon_resend(&dev));   /* the report and the audit, not acknowledged */
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(RECON_AUDIT, sent[n_sent - 1].type);
}

/* --- From the cloud ------------------------------------------------------------------------- */

static void test_a_fetch_is_answered_with_the_content_or_the_state(void)
{
    static const uint8_t no_domain[] = { 0xa2, 0x61, 'v', 0x01, 0x64, 'h', 'a', 's', 'h', 0x40 };
    uint8_t h[RECON_HASH_BYTES], other[RECON_HASH_BYTES];

    start();
    hash(NULL, level3, sizeof(level3), h);
    fetch("alpha", h);   /* offline: not owed */
    online();
    recon_receive(&dev, RECON_FETCH, no_domain, sizeof(no_domain));
    fetch("gamma", h);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(0, n_sent);

    memset(other, 0x5a, sizeof(other));
    fetch("alpha", other);   /* the cloud's view is old */
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(RECON_STATE, sent[0].type);

    fetch("alpha", h);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(RECON_CONTENT, sent[1].type);
    recon_span_t v, bytes;
    TEST_ASSERT_TRUE(recon_cbor_get(msg(1), "content", &v));
    TEST_ASSERT_TRUE(recon_cbor_bytes(v, RECON_CBOR_BSTR, &bytes));
    TEST_ASSERT_EQUAL_MEMORY(level3, bytes.p, sizeof(level3));

    store[1].len = sizeof(recon_head_t);   /* alpha's record lost its content */
    fetch("alpha", h);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(2, n_sent);   /* can't be written: not owed again */
}

static void test_a_change_that_is_malformed_resent_or_not_stored_isn_t_applied(void)
{
    static const uint8_t no_expect[] = { 0xa3, 0x61, 'n', 0x01, 0x61, 'v', 0x01, 0x66, 'd', 'o', 'm', 'a', 'i', 'n',
                                         0x65, 'a', 'l', 'p', 'h', 'a' };

    start();
    online();
    recon_receive(&dev, RECON_CHANGE, no_expect, sizeof(no_expect));
    change_to("gamma", 1, 0, 0, 1, level5, sizeof(level5), NULL);   /* no such domain */
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(0, n_sent);

    fail_only = writes + 1;
    change(1, 0, 0, level5, sizeof(level5));   /* storage refused: the cloud resends it */
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(0, n_sent);
    TEST_ASSERT_EQUAL_UINT(0, applied);

    change(1, 0, 0, level5, sizeof(level5));
    change(1, 0, 0, level5, sizeof(level5));   /* resent: answered, not applied again */
    TEST_ASSERT_EQUAL_UINT(1, applied);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(msg(n_sent - 1), "alpha"), "n"));

    change(2, 1, 0, NULL, 0);   /* neither content nor rebase */
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_UINT64(2, get_uint(msg(n_sent - 1), "rejected"));
}

/* CMD-4: how many may be taken is the module's to say (test_recon.c). */
static void test_a_change_too_many_is_dropped_before_anything_is_written(void)
{
    start();
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_trial(&dev, "alpha"));   /* one that writes a record before its own */
    online();
    const recon_head_t before = *head_of("alpha");
    unsigned was = writes;

    none_left = true;
    change(1, 0, 0, level5, sizeof(level5));
    TEST_ASSERT_EQUAL_UINT(1, asked);
    TEST_ASSERT_EQUAL_STRING("alpha", asked_domain);
    TEST_ASSERT_EQUAL_UINT(before.slot, asked_slot);
    TEST_ASSERT_FALSE(asked_off);
    TEST_ASSERT_EQUAL_UINT(was, writes);
    TEST_ASSERT_EQUAL_UINT(0, applied);
    TEST_ASSERT_EQUAL_MEMORY(&before, head_of("alpha"), sizeof(before));
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(0, n_sent);   /* no answer: as if it had been lost */

    none_left = false;                  /* the cloud sends it again */
    change(1, 0, 0, level5, sizeof(level5));
    TEST_ASSERT_EQUAL_UINT(1, applied);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(1, n_sent);
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(msg(0), "alpha"), "n"));
}

static void test_only_a_change_that_would_be_stored_is_one_of_the_limit_s(void)
{
    static const uint8_t other[RECON_HASH_BYTES] = { 1 };

    start();
    online();
    change(1, 0, 0, level5, sizeof(level5));
    TEST_ASSERT_EQUAL_UINT(1, asked);
    change(1, 0, 0, level5, sizeof(level5));                                   /* the same once more */
    change(2, 0, 0, level3, sizeof(level3));                                   /* for another state */
    change_to("alpha", 2, 1, 0, 2, level3, sizeof(level3), NULL);              /* in another schema */
    change_to("alpha", 2, 1, 0, 1, NULL, 0, other);                            /* a rebase to what it hasn't */
    change_to("gamma", 1, 0, 0, 1, level3, sizeof(level3), NULL);              /* no such domain */
    invalid = true;
    change(2, 1, 0, level3, sizeof(level3));
    invalid = false;
    TEST_ASSERT_EQUAL_UINT(1, asked);
    TEST_ASSERT_EQUAL_INT(RECON_OK, edit(level3, sizeof(level3), 1000));       /* a technician's */
    TEST_ASSERT_EQUAL_UINT(1, asked);
    change_to("alpha", 2, 1, 1, 1, NULL, 0, head_of("alpha")->hash);           /* a rebase writes the record */
    TEST_ASSERT_EQUAL_UINT(2, asked);
    TEST_ASSERT_EQUAL_UINT64(2, head_of("alpha")->n);
}

/* The empty map is off (RCN-21), if the domain isn't empty already. */
static void test_a_change_that_switches_a_domain_off_is_said_to(void)
{
    start();
    online();
    change_to("beta", 1, 0, 0, 1, empty, sizeof(empty), NULL);   /* off already */
    TEST_ASSERT_EQUAL_UINT(1, asked);
    TEST_ASSERT_FALSE(asked_off);
    change(1, 0, 0, empty, sizeof(empty));
    TEST_ASSERT_EQUAL_UINT(2, asked);
    TEST_ASSERT_TRUE(asked_off);
    change_to("alpha", 2, 1, 0, 1, NULL, 0, head_of("alpha")->hash);   /* a rebase to the empty map it has */
    TEST_ASSERT_EQUAL_UINT(3, asked);
    TEST_ASSERT_FALSE(asked_off);

    static const uint8_t one[] = { 0x01 };   /* a byte too, which an application may take: a number, not off */
    change(3, 2, 0, level5, sizeof(level5));
    change(4, 3, 0, one, sizeof(one));
    TEST_ASSERT_EQUAL_UINT(5, asked);
    TEST_ASSERT_FALSE(asked_off);
    TEST_ASSERT_EQUAL_UINT64(4, head_of("alpha")->n);
}

static void test_without_the_hook_every_change_is_taken(void)
{
    recon_hooks_t without = hooks;

    without.may_change = NULL;
    start();
    dev.hooks = &without;
    online();
    change(1, 0, 0, level5, sizeof(level5));
    TEST_ASSERT_EQUAL_UINT(1, applied);
    TEST_ASSERT_EQUAL_UINT(0, asked);
}

static void test_a_rebase_adopts_the_device_s_content_only_if_it_is_the_hash(void)
{
    uint8_t h[RECON_HASH_BYTES];

    start();
    online();
    TEST_ASSERT_EQUAL_INT(RECON_OK, edit(level5, sizeof(level5), 100));   /* drift: e = 1 */
    applied = 0;
    TEST_ASSERT_TRUE(recon_flush(&dev));
    n_sent = 0;

    hash(NULL, level3, sizeof(level3), h);   /* not the device's */
    change_to("alpha", 1, 0, 1, 1, NULL, 0, h);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(msg(0), "rejected"));

    hash(NULL, level5, sizeof(level5), h);
    change_to("alpha", 2, 0, 1, 1, NULL, 0, h);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    recon_span_t e = entry(msg(1), "alpha");
    TEST_ASSERT_EQUAL_UINT64(2, get_uint(e, "n"));
    TEST_ASSERT_EQUAL_UINT64(0, get_uint(e, "e"));
    TEST_ASSERT_EQUAL_UINT(0, applied);   /* the application has it already */
}

static void test_messages_not_cbor_of_another_version_or_type_are_ignored(void)
{
    static const uint8_t v2[] = { 0xa1, 0x61, 'v', 0x02 };
    static const uint8_t not_cbor[] = { 0xa1, 0x61 };

    start();
    online();
    recon_receive(&dev, RECON_CHANGE, not_cbor, sizeof(not_cbor));
    recon_receive(&dev, RECON_CHANGE, v2, sizeof(v2));
    recon_receive(&dev, RECON_STATE, v2 + 0, 0);   /* nothing */
    recon_receive(&dev, RECON_CONTENT, (const uint8_t *)"\xa1\x61v\x01", 4);   /* the device's own type */
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_EQUAL_INT(0, n_sent);
}

/* --- Local edits and the audit ------------------------------------------------------------- */

static void test_a_local_edit_is_refused_for_each_reason_and_changes_nothing(void)
{
    static uint8_t large[RECON_DOMAIN_BYTES + 1];

    start();
    TEST_ASSERT_EQUAL_INT(RECON_OK, edit(level5, sizeof(level5), 1000));
    TEST_ASSERT_EQUAL_INT(RECON_E_CLOCK, edit(level3, sizeof(level3), 999));   /* before the last trusted */
    TEST_ASSERT_EQUAL_INT(RECON_E_DOMAIN,
                          recon_local_edit(&dev, "gamma", level3, sizeof(level3), (const uint8_t *)"ok", 2, 1000, -1));
    verdict = RECON_E_EXPIRED;
    TEST_ASSERT_EQUAL_INT(RECON_E_EXPIRED, edit(level3, sizeof(level3), 1000));
    verdict = RECON_OK;
    licence_id_len = RECON_LICENCE_ID_BYTES + 1;
    TEST_ASSERT_EQUAL_INT(RECON_E_LICENCE_ID, edit(level3, sizeof(level3), 1000));
    licence_id_len = 5;
    licence_id_byte = 0xE2;   /* not UTF-8: the audit couldn't send it as text */
    TEST_ASSERT_EQUAL_INT(RECON_E_LICENCE_ID, edit(level3, sizeof(level3), 1000));
    licence_id_byte = 'L';
    TEST_ASSERT_EQUAL_INT(RECON_E_INVALID, edit(large, sizeof(large), 1000));
    TEST_ASSERT_TRUE(rejected_too_large);
    fail_only = writes + 1;   /* the event */
    TEST_ASSERT_EQUAL_INT(RECON_E_STORAGE, edit(level3, sizeof(level3), 1000));
    fail_only = writes + 2;   /* the domain, after its event: the event is voided */
    TEST_ASSERT_EQUAL_INT(RECON_E_STORAGE, edit(level3, sizeof(level3), 1000));
    TEST_ASSERT_EQUAL_UINT(1, applied);
    TEST_ASSERT_EQUAL_UINT32(1, head_of("alpha")->e);

    restart();   /* the voided event isn't one */
    TEST_ASSERT_EQUAL_UINT16(1, dev.queued);
}

static void test_an_edit_power_cut_short_is_voided_at_the_next_start(void)
{
    start();
    fail_from = writes + 2;   /* the event written, then nothing: power gone */
    TEST_ASSERT_EQUAL_INT(RECON_E_STORAGE, edit(level5, sizeof(level5), 1000));
    fail_from = 0;
    restart();
    TEST_ASSERT_EQUAL_UINT16(0, dev.queued);
    TEST_ASSERT_EQUAL_UINT32(0, head_of("alpha")->e);
    restart();   /* voided for good: written */
    TEST_ASSERT_EQUAL_UINT16(0, dev.queued);
}

static void test_a_start_that_cant_void_an_edit_cut_short_fails(void)
{
    start();
    fail_from = writes + 2;
    TEST_ASSERT_EQUAL_INT(RECON_E_STORAGE, edit(level5, sizeof(level5), 1000));
    fail_from = 0;
    memset(&dev, 0, sizeof(dev));
    fail_only = writes + 2;   /* the counters, then the void */
    TEST_ASSERT_EQUAL_INT(RECON_E_STORAGE, recon_init(&dev, &hooks, SERIAL));
}

static void test_the_audit_goes_in_batches_counts_what_it_lost_and_survives_a_restart(void)
{
    const unsigned edits = RECON_AUDIT_EVENTS + 4U;   /* the oldest 4 overwritten */

    start();
    licence_id_len = RECON_LICENCE_ID_BYTES;   /* long events: a packet holds only some */
    for (unsigned i = 0; i < edits; i++) {
        TEST_ASSERT_EQUAL_INT(RECON_OK, edit(i % 2 ? level3 : level5, sizeof(level3), 1000 + i));
    }
    TEST_ASSERT_EQUAL_UINT32(4, dev.counts.lost);
    TEST_ASSERT_EQUAL_UINT16(RECON_AUDIT_EVENTS, dev.queued);

    restart();   /* what storage says: the queue, and the count of the lost */
    TEST_ASSERT_EQUAL_UINT16(RECON_AUDIT_EVENTS, dev.queued);
    TEST_ASSERT_EQUAL_UINT32(4, dev.counts.lost);
    TEST_ASSERT_EQUAL_UINT32(edits + 1U, dev.next_seq);

    recon_connect(&dev);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    recon_span_t audit = msg(n_sent - 1), events;
    TEST_ASSERT_EQUAL_INT(RECON_AUDIT, sent[n_sent - 1].type);
    TEST_ASSERT_EQUAL_UINT64(4, get_uint(audit, "lost"));
    TEST_ASSERT_EQUAL_UINT64(dev.counts.life, get_uint(audit, "life"));
    uint64_t count;
    TEST_ASSERT_TRUE(recon_cbor_get(audit, "events", &events));
    TEST_ASSERT_TRUE(recon_cbor_array(events, &count, &events));
    TEST_ASSERT_TRUE(count > 0 && count < RECON_AUDIT_EVENTS);   /* one packet's worth */
    uint64_t last = get_uint(events, "seq");
    TEST_ASSERT_EQUAL_UINT64(5, last);   /* the oldest kept */
    for (uint64_t i = 1; i < count; i++) {
        TEST_ASSERT_TRUE(recon_cbor_next(&events));
    }
    last = get_uint(events, "seq");

    ack(RECON_AUDIT_ACK, 0);   /* nothing it has: ignored */
    ack(RECON_AUDIT_ACK, edits + 1U);
    TEST_ASSERT_EQUAL_UINT16(RECON_AUDIT_EVENTS, dev.queued);
    fail_only = writes + 1;
    ack(RECON_AUDIT_ACK, last);   /* the counters not written: still queued */
    TEST_ASSERT_EQUAL_UINT16(RECON_AUDIT_EVENTS, dev.queued);
    n_sent = 0;
    ack(RECON_AUDIT_ACK, last);
    TEST_ASSERT_EQUAL_UINT16(RECON_AUDIT_EVENTS - count, dev.queued);
    TEST_ASSERT_TRUE(recon_flush(&dev));   /* the next batch, at once */
    TEST_ASSERT_EQUAL_INT(RECON_AUDIT, sent[0].type);

    restart();   /* the acknowledged ones stay so */
    TEST_ASSERT_EQUAL_UINT16(RECON_AUDIT_EVENTS - count, dev.queued);
}

/* A bit flipped in a record, as failing flash does. */
static void flip(uint32_t id, size_t offset, uint8_t bits)
{
    TEST_ASSERT_TRUE(store[id].has && offset < store[id].len);
    store[id].data[offset] ^= bits;
}

/* --- The fallback (step 19) ----------------------------------------------------------------- */

static long content_of(const char *name, uint8_t *buf)
{
    return recon_read_content(&dev, name, buf, RECON_DOMAIN_BYTES);
}

static void test_only_a_domain_there_goes_on_trial(void)
{
    start();
    TEST_ASSERT_EQUAL_INT(RECON_E_DOMAIN, recon_trial(&dev, "gamma"));
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_trial(&dev, "alpha"));
    TEST_ASSERT_EQUAL_INT(RECON_FALLBACK_NONE, recon_fall_back(&dev, "gamma", NULL, 0, NULL));
}

static void test_a_change_on_trial_keeps_what_it_had_until_a_connection_is_answered(void)
{
    uint8_t buf[RECON_DOMAIN_BYTES];

    start();
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_trial(&dev, "alpha"));
    online();
    change(1, 0, 0, level5, sizeof(level5));
    change(2, 1, 0, empty, sizeof(empty));   /* a second while on trial: what it had is still the first's */
    TEST_ASSERT_TRUE(head_of("alpha")->on_trial);
    TEST_ASSERT_EQUAL_UINT32(0, head_of("alpha")->trial_n);
    TEST_ASSERT_TRUE(store[RECON_ID_TRIAL(head_of("alpha")->slot)].has);
    change_to("beta", 1, 0, 0, 1, level5, sizeof(level5), NULL);   /* not on trial */
    TEST_ASSERT_FALSE(head_of("beta")->on_trial);

    restart();   /* the trial survives it */
    TEST_ASSERT_TRUE(head_of("alpha")->on_trial);
    TEST_ASSERT_EQUAL_INT((long)sizeof(empty), content_of("alpha", buf));
    TEST_ASSERT_TRUE(recon_answered(&dev));
    TEST_ASSERT_FALSE(head_of("alpha")->on_trial);
    restart();
    TEST_ASSERT_FALSE(head_of("alpha")->on_trial);
    TEST_ASSERT_EQUAL_UINT32(2, head_of("alpha")->n);
}

static void test_a_change_whose_content_before_cant_be_kept_isnt_applied(void)
{
    start();
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_trial(&dev, "alpha"));
    online();
    fail_only = writes + 1;   /* the trial's record */
    change(1, 0, 0, level5, sizeof(level5));
    TEST_ASSERT_EQUAL_UINT(0, applied);
    TEST_ASSERT_EQUAL_UINT32(0, head_of("alpha")->n);
    TEST_ASSERT_FALSE(head_of("alpha")->on_trial);

    change(1, 0, 0, level5, sizeof(level5));   /* the cloud's resend */
    TEST_ASSERT_EQUAL_UINT(1, applied);
    TEST_ASSERT_TRUE(head_of("alpha")->on_trial);

    flip(RECON_ID_DOMAIN(head_of("alpha")->slot), sizeof(recon_head_t), 0x01);   /* now unreadable */
    change(2, 1, 0, empty, sizeof(empty));
    TEST_ASSERT_EQUAL_UINT32(2, head_of("alpha")->n);   /* on trial already: nothing to read */
}

static void test_a_change_taken_back_restores_what_it_had_and_is_reported_until_the_next(void)
{
    uint8_t buf[RECON_DOMAIN_BYTES];
    uint32_t rejected_n = 0;

    start();
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_trial(&dev, "alpha"));
    online();
    change(1, 0, 0, level5, sizeof(level5));
    TEST_ASSERT_TRUE(recon_flush(&dev));
    n_sent = 0;
    applied = 0;

    TEST_ASSERT_EQUAL_INT(RECON_FALLBACK_BEFORE, recon_fall_back(&dev, "alpha", NULL, 0, &rejected_n));
    TEST_ASSERT_EQUAL_UINT32(1, rejected_n);
    TEST_ASSERT_EQUAL_UINT(1, applied);
    TEST_ASSERT_EQUAL_INT((long)sizeof(level3), content_of("alpha", buf));
    TEST_ASSERT_EQUAL_MEMORY(level3, buf, sizeof(level3));
    TEST_ASSERT_FALSE(head_of("alpha")->on_trial);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    recon_span_t e = entry(msg(n_sent - 1), "alpha");
    TEST_ASSERT_EQUAL_UINT64(0, get_uint(e, "n"));
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(e, "rejected"));

    restart();   /* still said */
    online();
    TEST_ASSERT_EQUAL_UINT32(1, head_of("alpha")->back);
    TEST_ASSERT_TRUE(head_of("alpha")->has_back);

    change(2, 0, 0, level5, sizeof(level5));   /* the cloud's next: it has decided again */
    TEST_ASSERT_FALSE(head_of("alpha")->has_back);
    TEST_ASSERT_TRUE(recon_flush(&dev));
    TEST_ASSERT_FALSE(has(entry(msg(n_sent - 1), "alpha"), "rejected"));
}

static void test_content_that_had_passed_falls_back_to_the_initial(void)
{
    uint8_t buf[RECON_DOMAIN_BYTES];
    uint32_t rejected_n = 0;

    start();
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_trial(&dev, "alpha"));
    online();
    change(1, 0, 0, level5, sizeof(level5));
    TEST_ASSERT_TRUE(recon_answered(&dev));
    TEST_ASSERT_TRUE(recon_answered(&dev));   /* nothing on trial: nothing written */

    TEST_ASSERT_EQUAL_INT(RECON_FALLBACK_INITIAL, recon_fall_back(&dev, "alpha", NULL, 0, &rejected_n));
    TEST_ASSERT_EQUAL_UINT32(1, rejected_n);
    TEST_ASSERT_EQUAL_UINT32(0, head_of("alpha")->n);
    TEST_ASSERT_EQUAL_INT((long)sizeof(empty), content_of("alpha", buf));   /* NULL: the empty map */
    /* At n 0, the device's own: nothing more to take back. */
    TEST_ASSERT_EQUAL_INT(RECON_FALLBACK_NONE, recon_fall_back(&dev, "alpha", NULL, 0, NULL));

    change(2, 0, 0, level5, sizeof(level5));
    TEST_ASSERT_TRUE(recon_answered(&dev));
    TEST_ASSERT_EQUAL_INT(RECON_FALLBACK_INITIAL, recon_fall_back(&dev, "alpha", level3, sizeof(level3), NULL));
    TEST_ASSERT_EQUAL_INT((long)sizeof(level3), content_of("alpha", buf));
    TEST_ASSERT_EQUAL_MEMORY(level3, buf, sizeof(level3));
}

static void test_the_device_s_own_content_is_never_taken_back(void)
{
    start();
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_trial(&dev, "alpha"));
    online();
    TEST_ASSERT_EQUAL_INT(RECON_FALLBACK_NONE, recon_fall_back(&dev, "alpha", NULL, 0, NULL));   /* n 0 */

    change(1, 0, 0, level5, sizeof(level5));
    TEST_ASSERT_EQUAL_INT(RECON_OK, edit(level3, sizeof(level3), 100));   /* ends the trial */
    TEST_ASSERT_FALSE(head_of("alpha")->on_trial);
    TEST_ASSERT_EQUAL_INT(RECON_FALLBACK_NONE, recon_fall_back(&dev, "alpha", NULL, 0, NULL));   /* e 1 */
}

static void test_a_firmware_update_ends_a_trial(void)
{
    start();
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_trial(&dev, "alpha"));
    online();
    change(1, 0, 0, level5, sizeof(level5));
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_update_schema(&dev, "alpha", 2, level3, sizeof(level3)));
    TEST_ASSERT_FALSE(head_of("alpha")->on_trial);
}

static void test_a_trial_record_lost_or_damaged_falls_back_to_the_initial(void)
{
    static const struct {
        size_t offset;
        uint8_t bits;
    } faults[] = {
        { offsetof(recon_trial_t, format), 0x01 },
        { offsetof(recon_trial_t, slot), 0x01 },
        { offsetof(recon_trial_t, len), 0x01 },
        { offsetof(recon_trial_t, crc), 0x01 },
        { sizeof(recon_trial_t) + 1U, 0x01 },   /* the content */
    };

    for (size_t k = 0; k <= sizeof(faults) / sizeof(faults[0]); k++) {
        setUp();
        start();
        TEST_ASSERT_EQUAL_INT(RECON_OK, recon_trial(&dev, "alpha"));
        online();
        change(1, 0, 0, level5, sizeof(level5));
        uint32_t id = RECON_ID_TRIAL(head_of("alpha")->slot);
        if (k < sizeof(faults) / sizeof(faults[0])) {
            flip(id, faults[k].offset, faults[k].bits);
        } else {
            store[id].has = false;   /* lost */
        }
        TEST_ASSERT_EQUAL_INT(RECON_FALLBACK_INITIAL, recon_fall_back(&dev, "alpha", NULL, 0, NULL));
    }
}

/* alpha's header in RAM, to change. */
static recon_head_t *alpha_in_ram(void)
{
    int i = 0;
    while (i < dev.count - 1 && strcmp(dev.domains[i].head.name, "alpha") != 0) {
        i++;
    }
    TEST_ASSERT_EQUAL_STRING("alpha", dev.domains[i].head.name);
    return &dev.domains[i].head;
}

static void test_a_trial_record_whose_content_isnt_the_one_named_falls_back_to_the_initial(void)
{
    start();
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_trial(&dev, "alpha"));
    online();
    change(1, 0, 0, level5, sizeof(level5));
    recon_head_t *h = alpha_in_ram();
    h->trial_hash[0] ^= 1U;   /* the header names another */
    TEST_ASSERT_EQUAL_INT(RECON_FALLBACK_INITIAL, recon_fall_back(&dev, "alpha", NULL, 0, NULL));

    setUp();
    start();
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_trial(&dev, "alpha"));
    online();
    change(1, 0, 0, level5, sizeof(level5));
    alpha_in_ram()->trial_len = RECON_DOMAIN_BYTES + 1U;   /* can't be read whole */
    TEST_ASSERT_EQUAL_INT(RECON_FALLBACK_INITIAL, recon_fall_back(&dev, "alpha", NULL, 0, NULL));
}

static void test_storage_refusing_the_fallback_or_the_pass_changes_nothing(void)
{
    start();
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_trial(&dev, "alpha"));
    online();
    change(1, 0, 0, level5, sizeof(level5));
    applied = 0;

    fail_only = writes + 1;
    TEST_ASSERT_EQUAL_INT(RECON_FALLBACK_NONE, recon_fall_back(&dev, "alpha", NULL, 0, NULL));
    TEST_ASSERT_EQUAL_UINT(0, applied);
    TEST_ASSERT_EQUAL_UINT32(1, head_of("alpha")->n);

    fail_only = writes + 1;
    TEST_ASSERT_FALSE(recon_answered(&dev));
    TEST_ASSERT_TRUE(head_of("alpha")->on_trial);   /* to pass at the next answer */

    flip(RECON_ID_DOMAIN(head_of("alpha")->slot), sizeof(recon_head_t), 0x01);   /* its content unreadable */
    TEST_ASSERT_FALSE(recon_answered(&dev));
    TEST_ASSERT_TRUE(head_of("alpha")->on_trial);
}

/* --- Storage damaged (RCN-14) ---------------------------------------------------------------- */

/* RAM gone, storage kept, and nothing added again: what the start makes
 * of storage alone. */
static void start_on_storage(void)
{
    memset(&dev, 0, sizeof(dev));
    n_sent = 0;
    TEST_ASSERT_EQUAL_INT(RECON_OK, recon_init(&dev, &hooks, SERIAL));
}

static void test_a_domain_record_with_any_bit_flipped_is_dropped_and_counted(void)
{
    static const struct {
        size_t offset;      /* in alpha's record */
        uint8_t bits;
    } faults[] = {
        { sizeof(recon_head_t) + sizeof(level3) - 1U, 0x04 },   /* the content: {"level": 7}, still valid */
        { sizeof(recon_head_t), 0x01 },                          /* the content: no longer CBOR */
        { offsetof(recon_head_t, n), 0x01 },                     /* a count */
        { offsetof(recon_head_t, len), 0x01 },
        { offsetof(recon_head_t, hash), 0x80 },
        { offsetof(recon_head_t, crc), 0x01 },
        { offsetof(recon_head_t, name), 0x20 },                  /* "Alpha" */
        { offsetof(recon_head_t, format), 0x01 },                /* fields a CRC alone would pass */
        { offsetof(recon_head_t, slot), 0x01 },
        { offsetof(recon_head_t, name_len), 0x05 },              /* 0 */
        { offsetof(recon_head_t, name_len), 0x10 },              /* over RECON_NAME_BYTES */
        { offsetof(recon_head_t, name) + 5U, 0x41 },             /* no NUL after "alpha" */
        { offsetof(recon_head_t, len) + 1U, 0x02 },              /* over RECON_DOMAIN_BYTES */
        { offsetof(recon_head_t, on_trial), 0x02 },              /* flags that aren't 0 or 1 */
        { offsetof(recon_head_t, has_back), 0x02 },
        { offsetof(recon_head_t, trial_len) + 1U, 0x04 },        /* over RECON_DOMAIN_BYTES */
    };
    uint8_t buf[RECON_DOMAIN_BYTES];

    for (size_t k = 0; k < sizeof(faults) / sizeof(faults[0]); k++) {
        setUp();
        start();
        flip(RECON_ID_DOMAIN(head_of("alpha")->slot), faults[k].offset, faults[k].bits);
        start_on_storage();
        TEST_ASSERT_EQUAL_UINT8(1, dev.damaged);
        TEST_ASSERT_EQUAL_UINT8(1, dev.count);   /* beta only */
        TEST_ASSERT_EQUAL_INT(-1, recon_read_content(&dev, "alpha", buf, sizeof(buf)));
        /* The application starts it again, as a domain it never had. */
        TEST_ASSERT_EQUAL_INT(RECON_OK, recon_add_domain(&dev, "alpha", 1, level3, sizeof(level3)));
        start_on_storage();
        TEST_ASSERT_EQUAL_UINT8(0, dev.damaged);
        TEST_ASSERT_EQUAL_INT((long)sizeof(level3), recon_read_content(&dev, "alpha", buf, sizeof(buf)));
    }
}

static void test_a_content_damaged_after_the_start_isnt_read(void)
{
    uint8_t buf[RECON_DOMAIN_BYTES];

    start();
    flip(RECON_ID_DOMAIN(head_of("alpha")->slot), sizeof(recon_head_t) + sizeof(level3) - 1U, 0x04);
    TEST_ASSERT_EQUAL_INT(-1, recon_read_content(&dev, "alpha", buf, sizeof(buf)));
}

static void test_damaged_counters_start_a_new_life(void)
{
    static const size_t offsets[] = { offsetof(recon_counts_t, acked), offsetof(recon_counts_t, format) };

    for (size_t k = 0; k < sizeof(offsets) / sizeof(offsets[0]); k++) {
        setUp();
        start();
        uint32_t life = dev.counts.life;
        flip(RECON_ID_COUNTS, offsets[k], 0x01);
        life_bytes[0] = 0x55, life_bytes[1] = 0x66, life_bytes[2] = 0x77, life_bytes[3] = 0x88;
        start_on_storage();
        TEST_ASSERT_EQUAL_UINT8(1, dev.damaged);
        TEST_ASSERT_TRUE(dev.counts.life != life);
        TEST_ASSERT_EQUAL_UINT32(1, dev.counts.report_block);   /* numbers start again */
        TEST_ASSERT_EQUAL_UINT8(2, dev.count);                  /* the domains are kept */
    }
}

static void test_a_damaged_audit_event_that_cant_be_voided_or_counted_fails_the_start(void)
{
    for (unsigned k = 2; k <= 3; k++) {   /* after the counters: the void, then the count of the lost */
        setUp();
        start();
        TEST_ASSERT_EQUAL_INT(RECON_OK, edit(level5, sizeof(level5), 1000));
        flip(RECON_ID_EVENT(head_of("alpha")->edit_seq), offsetof(recon_event_t, at), 0x01);
        memset(&dev, 0, sizeof(dev));
        fail_only = writes + k;
        TEST_ASSERT_EQUAL_INT(RECON_E_STORAGE, recon_init(&dev, &hooks, SERIAL));
        TEST_ASSERT_EQUAL_UINT8(2, dev.count);   /* the domains are read all the same */
    }
}

static void test_a_damaged_audit_event_is_counted_lost_once(void)
{
    static const size_t offsets[] = { offsetof(recon_event_t, at), offsetof(recon_event_t, format) };

    for (size_t k = 0; k < sizeof(offsets) / sizeof(offsets[0]); k++) {
        setUp();
        start();
        TEST_ASSERT_EQUAL_INT(RECON_OK, edit(level5, sizeof(level5), 1000));
        uint32_t seq = head_of("alpha")->edit_seq;
        flip(RECON_ID_EVENT(seq), offsets[k], 0x01);
        start_on_storage();
        TEST_ASSERT_EQUAL_UINT8(1, dev.damaged);
        TEST_ASSERT_EQUAL_UINT32(1, dev.counts.lost);
        TEST_ASSERT_EQUAL_UINT16(0, dev.queued);
        start_on_storage();   /* voided in place: not counted again */
        TEST_ASSERT_EQUAL_UINT8(0, dev.damaged);
        TEST_ASSERT_EQUAL_UINT32(1, dev.counts.lost);
    }
}

static void test_the_events_of_a_damaged_domain_are_counted_lost(void)
{
    start();
    TEST_ASSERT_EQUAL_INT(RECON_OK, edit(level5, sizeof(level5), 1000));
    TEST_ASSERT_EQUAL_UINT16(1, dev.queued);
    flip(RECON_ID_DOMAIN(head_of("alpha")->slot), offsetof(recon_head_t, e), 0x02);
    start_on_storage();
    TEST_ASSERT_EQUAL_UINT8(1, dev.damaged);
    TEST_ASSERT_EQUAL_UINT16(0, dev.queued);       /* its domain is gone: it can't be sent */
    TEST_ASSERT_EQUAL_UINT32(1, dev.counts.lost);  /* but the audit says one was lost */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_new_device_takes_a_life_never_0_and_keeps_it);
    RUN_TEST(test_a_start_whose_counters_cant_be_written_fails);
    RUN_TEST(test_a_start_that_storage_refuses_still_reads_what_it_has);
    RUN_TEST(test_adding_a_domain_refuses_a_bad_name_a_second_one_too_many_and_bad_content);
    RUN_TEST(test_reading_a_content_needs_its_domain_and_the_room_for_it);
    RUN_TEST(test_a_firmware_update_converts_a_domain_and_reports_where_it_came_from);
    RUN_TEST(test_a_block_that_runs_out_takes_the_next_and_writes_it);
    RUN_TEST(test_what_cant_be_sent_now_stays_owed);
    RUN_TEST(test_offline_nothing_is_sent_and_a_connection_s_owings_end_with_it);
    RUN_TEST(test_the_resend_timer_sends_what_the_domains_have_now_and_the_audit);
    RUN_TEST(test_a_fetch_is_answered_with_the_content_or_the_state);
    RUN_TEST(test_a_change_that_is_malformed_resent_or_not_stored_isn_t_applied);
    RUN_TEST(test_a_change_too_many_is_dropped_before_anything_is_written);
    RUN_TEST(test_only_a_change_that_would_be_stored_is_one_of_the_limit_s);
    RUN_TEST(test_a_change_that_switches_a_domain_off_is_said_to);
    RUN_TEST(test_without_the_hook_every_change_is_taken);
    RUN_TEST(test_a_rebase_adopts_the_device_s_content_only_if_it_is_the_hash);
    RUN_TEST(test_messages_not_cbor_of_another_version_or_type_are_ignored);
    RUN_TEST(test_a_local_edit_is_refused_for_each_reason_and_changes_nothing);
    RUN_TEST(test_an_edit_power_cut_short_is_voided_at_the_next_start);
    RUN_TEST(test_a_start_that_cant_void_an_edit_cut_short_fails);
    RUN_TEST(test_the_audit_goes_in_batches_counts_what_it_lost_and_survives_a_restart);
    RUN_TEST(test_only_a_domain_there_goes_on_trial);
    RUN_TEST(test_a_change_on_trial_keeps_what_it_had_until_a_connection_is_answered);
    RUN_TEST(test_a_change_whose_content_before_cant_be_kept_isnt_applied);
    RUN_TEST(test_a_change_taken_back_restores_what_it_had_and_is_reported_until_the_next);
    RUN_TEST(test_content_that_had_passed_falls_back_to_the_initial);
    RUN_TEST(test_the_device_s_own_content_is_never_taken_back);
    RUN_TEST(test_a_firmware_update_ends_a_trial);
    RUN_TEST(test_a_trial_record_lost_or_damaged_falls_back_to_the_initial);
    RUN_TEST(test_a_trial_record_whose_content_isnt_the_one_named_falls_back_to_the_initial);
    RUN_TEST(test_storage_refusing_the_fallback_or_the_pass_changes_nothing);
    RUN_TEST(test_a_domain_record_with_any_bit_flipped_is_dropped_and_counted);
    RUN_TEST(test_a_content_damaged_after_the_start_isnt_read);
    RUN_TEST(test_damaged_counters_start_a_new_life);
    RUN_TEST(test_a_damaged_audit_event_that_cant_be_voided_or_counted_fails_the_start);
    RUN_TEST(test_a_damaged_audit_event_is_counted_lost_once);
    RUN_TEST(test_the_events_of_a_damaged_domain_are_counted_lost);
    return UNITY_END();
}
