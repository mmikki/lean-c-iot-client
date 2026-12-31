/*
 * The C spike's replay on QEMU's mps2-an386: a Cortex-M4 with FreeRTOS,
 * the device built at -Os as a firmware builds it, its hash and licence
 * verifier on the client's Mbed TLS.
 *
 * The trace (record.py) is what the C device was given in the Python
 * simulation and what it did there. The replay gives this build the
 * same: every call, every message from the cloud, every licence, and the
 * answers of the hooks it can't compute itself, the schema checks and
 * the storage's power failures. It checks that the device sends the same
 * bytes, writes the same records and returns the same results. The hash
 * and the P-256 verifier are the target's own, on PSA Crypto.
 *
 * Prints a summary on UART0 and exits with 0, or with 1 at the first
 * difference.
 */
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "board.h"
#include "test_entropy.h"

#include <mbedtls/memory_buffer_alloc.h>

#include "recon_cbor.h"
#include "recon_psa.h"

/* The trace, in flash. */
extern const uint8_t recon_trace[], recon_trace_end[];
__asm__(".section .rodata.recon_trace,\"a\"\n"
        ".balign 4\n"
        ".global recon_trace\n"
        "recon_trace:\n"
        ".incbin \"" RECON_TRACE "\"\n"
        ".global recon_trace_end\n"
        "recon_trace_end:\n"
        ".previous\n");

enum { OP_NEW, OP_INIT, OP_ADD, OP_UPDATE, OP_CONNECT = 5, OP_DISCONNECT, OP_RESEND, OP_RECEIVE, OP_EDIT,
       OP_SET_COUNT, OP_KEY, OP_TRIAL, OP_ANSWERED, OP_FALL_BACK };
enum { EV_SEND, EV_VALID, EV_WRITE, EV_RANDOM };

/* --- Storage: records by number, each replaced whole ------------------------------------ */

#define RECORDS RECON_RECORDS
#define RECORD_BYTES (sizeof(recon_head_t) + RECON_DOMAIN_BYTES)

static uint8_t records[RECORDS][RECORD_BYTES];
static long lens[RECORDS];

/* --- The replay's state ---------------------------------------------------------------- */

#define STACK_WORDS 4096u

static recon_device_t dev;
static recon_hooks_t hooks;
static recon_psa_licensing_t lic;
static bool keyed;
static char serial[32];
static recon_span_t events;     /* the operation's hook calls still to come */
static uint64_t left;
static unsigned long op_no, devices, sends, writes, valids, edits, edits_ok;
static const char *failure;

static void say(const char *s)
{
    board_write(s, strlen(s));
}

static void fail(const char *why)
{
    if (failure == NULL) {
        failure = why;
    }
}

/* The next item of a sequence: an unsigned integer, or a string. */
static uint64_t take_uint(recon_span_t *it)
{
    uint64_t v = 0;
    if (!recon_cbor_uint(*it, &v)) {
        fail("the trace: an integer expected");
    }
    (void)recon_cbor_next(it);
    return v;
}

static recon_span_t take_bytes(recon_span_t *it, int major)
{
    recon_span_t v = {NULL, 0};
    if (!recon_cbor_bytes(*it, major, &v)) {
        fail("the trace: a string expected");
    }
    (void)recon_cbor_next(it);
    return v;
}

/* A text string, with its NUL, as the device takes it. */
static const char *take_text(recon_span_t *it, char *buf, size_t cap)
{
    recon_span_t v = take_bytes(it, RECON_CBOR_TSTR);
    if (v.len >= cap) {
        fail("the trace: a text too long");
        v.len = 0;
    }
    memcpy(buf, v.p, v.len);
    buf[v.len] = '\0';
    return buf;
}

/* The next hook call the trace has for this operation: its fields after
 * its kind. */
static bool expect(uint64_t kind, recon_span_t *fields)
{
    uint64_t n;
    if (left == 0) {
        fail("a hook call the simulation's device didn't make");
        return false;
    }
    recon_span_t ev = events;
    left--;
    (void)recon_cbor_next(&events);
    if (!recon_cbor_array(ev, &n, fields) || take_uint(fields) != kind) {
        fail("another hook call than the simulation's device made");
        return false;
    }
    return true;
}

static uint32_t fnv(uint32_t x, const uint8_t *p, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        x = (x ^ p[i]) * 0x01000193u;
    }
    return x;
}

/* --- The hooks ------------------------------------------------------------------------------ */

static bool valid(void *ctx, const char *domain, uint32_t schema, const uint8_t *content, size_t len)
{
    recon_span_t f;
    (void)ctx, (void)domain, (void)schema, (void)content, (void)len;
    valids++;
    return expect(EV_VALID, &f) && take_uint(&f) != 0;
}

/* The life the simulation's device took (the draft, 2.3): its bytes. */
static void random_bytes(void *ctx, uint8_t *out, size_t len)
{
    recon_span_t f;
    (void)ctx;
    memset(out, 0, len);
    if (expect(EV_RANDOM, &f)) {
        recon_span_t got = take_bytes(&f, RECON_CBOR_BSTR);
        if (got.len != len) {
            fail("the trace: random bytes of another length");
            return;
        }
        memcpy(out, got.p, len);
    }
}

static bool send(void *ctx, recon_type_t type, const uint8_t *payload, size_t len)
{
    recon_span_t f;
    (void)ctx;
    sends++;
    if (!expect(EV_SEND, &f)) {
        return true;
    }
    uint64_t t = take_uint(&f);
    recon_span_t want = take_bytes(&f, RECON_CBOR_BSTR);
    if (t != (uint64_t)type || want.len != len || memcmp(want.p, payload, len) != 0) {
        fail("a message the simulation's device didn't send");
    }
    return true;
}

static void apply(void *ctx, const char *domain, uint32_t schema, const uint8_t *content, size_t len)
{
    (void)ctx, (void)domain, (void)schema, (void)content, (void)len;
}

static long read_record(void *ctx, uint32_t id, size_t offset, uint8_t *buf, size_t len)
{
    (void)ctx;
    if (id >= RECORDS || lens[id] < 0) {
        return -1;
    }
    size_t have = (size_t)lens[id];
    size_t n = offset >= have ? 0 : (have - offset < len ? have - offset : len);
    memcpy(buf, records[id] + offset, n);
    return (long)n;
}

static bool write_record(void *ctx, uint32_t id, const uint8_t *head, size_t head_len, const uint8_t *body,
                         size_t body_len)
{
    recon_span_t f;
    (void)ctx;
    writes++;
    if (!expect(EV_WRITE, &f)) {
        return false;
    }
    uint64_t want_id = take_uint(&f), want_hash = take_uint(&f), applied = take_uint(&f), done = take_uint(&f);
    uint32_t hash = fnv(fnv(0x811C9DC5u, head, head_len), body, body_len);
    if (want_id != id || want_hash != hash) {
        fail("a record the simulation's device didn't write");
        return false;
    }
    if (id >= RECORDS || head_len + body_len > RECORD_BYTES) {
        fail("a record larger than its place");
        return false;
    }
    if (applied) {   /* else power failed before it, or storage refused it */
        memcpy(records[id], head, head_len);
        if (body_len > 0) {
            memcpy(records[id] + head_len, body, body_len);
        }
        lens[id] = (long)(head_len + body_len);
    }
    return done != 0;
}

/* --- One operation ---------------------------------------------------------------------- */

/* The licensing server's key, or none. */
static void key(recon_span_t point)
{
    if (keyed) {
        (void)psa_destroy_key(lic.key);
        keyed = false;
    }
    if (point.len > 0) {
        if (recon_psa_licensing(&lic, point.p, point.len) != PSA_SUCCESS) {
            fail("the licensing server's key");
        }
        keyed = true;
    }
}

static void operation(recon_span_t op)
{
    static char name[RECON_NAME_BYTES + 2];
    uint64_t n;
    recon_span_t it;
    if (!recon_cbor_array(op, &n, &it)) {
        fail("the trace: an operation expected");
        return;
    }
    uint64_t code = take_uint(&it);
    if (code == OP_NEW) {   /* a new device: empty storage, and its licensing server's key */
        take_text(&it, serial, sizeof serial);
        memset(lens, 0xff, sizeof lens);
        key(take_bytes(&it, RECON_CBOR_BSTR));
        devices++;
        return;
    }
    if (code == OP_KEY) {   /* another licensing server's, from now on */
        key(take_bytes(&it, RECON_CBOR_BSTR));
        return;
    }
    /* The arguments, then the result and the hook calls. */
    recon_span_t a = it;
    for (uint64_t k = 1; k < n - 2; k++) {
        (void)recon_cbor_next(&it);
    }
    uint64_t result = take_uint(&it);
    if (!recon_cbor_array(it, &left, &events)) {
        fail("the trace: the hook calls expected");
        return;
    }
    long got = 0;
    switch (code) {
    case OP_INIT:
        got = recon_init(&dev, &hooks, serial);
        break;
    case OP_ADD:
    case OP_UPDATE: {
        take_text(&a, name, sizeof name);
        uint32_t schema = (uint32_t)take_uint(&a);
        recon_span_t content = take_bytes(&a, RECON_CBOR_BSTR);
        got = code == OP_ADD ? recon_add_domain(&dev, name, schema, content.p, content.len)
                             : recon_update_schema(&dev, name, schema, content.p, content.len);
        break;
    }
    case OP_CONNECT:
        recon_connect(&dev);
        break;
    case OP_DISCONNECT:
        recon_disconnect(&dev);
        break;
    case OP_RESEND:
        got = recon_resend(&dev);
        break;
    case OP_RECEIVE: {
        uint64_t type = take_uint(&a);
        recon_span_t payload = take_bytes(&a, RECON_CBOR_BSTR);
        recon_receive(&dev, (recon_type_t)type, payload.p, payload.len);
        break;
    }
    case OP_EDIT: {
        take_text(&a, name, sizeof name);
        recon_span_t content = take_bytes(&a, RECON_CBOR_BSTR);
        recon_span_t licence = take_bytes(&a, RECON_CBOR_BSTR);
        uint64_t now = take_uint(&a);
        int32_t reason = (int32_t)take_uint(&a) - 1;
        got = recon_local_edit(&dev, name, content.p, content.len, licence.p, licence.len, now, reason);
        edits++;
        edits_ok += got == RECON_OK;
        break;
    }
    case OP_SET_COUNT:
        dev.in_block = (uint32_t)take_uint(&a);
        break;
    case OP_TRIAL:
        take_text(&a, name, sizeof name);
        got = recon_trial(&dev, name);
        break;
    case OP_ANSWERED:
        got = recon_answered(&dev);
        break;
    case OP_FALL_BACK:   /* the initial content: the empty map, as the simulation's */
        take_text(&a, name, sizeof name);
        got = recon_fall_back(&dev, name, NULL, 0, NULL);
        break;
    default:
        fail("the trace: an unknown operation");
        return;
    }
    (void)recon_flush(&dev);   /* as the simulation's device: what the call owes, at once */
    if ((uint64_t)got != result) {
        fail("a result other than the simulation's device's");
    }
    if (left != 0) {
        fail("a hook call the simulation's device made, and this one didn't");
    }
}

/* --- The run ------------------------------------------------------------------------------- */

static uint64_t count;
static recon_span_t first;
static unsigned long stack, ms;
static TaskHandle_t main_task;

/* The operations, in a task of their own, so its stack is theirs: the
 * device's, its hooks' and the replay's reading of each operation. */
static void device_task(void *arg)
{
    recon_span_t op = first;
    (void)arg;
    TickType_t start = xTaskGetTickCount();
    for (op_no = 0; op_no < count && failure == NULL; op_no++) {
        operation(op);
        (void)recon_cbor_next(&op);
    }
    ms = (unsigned long)((xTaskGetTickCount() - start) * portTICK_PERIOD_MS);
    stack = (unsigned long)(STACK_WORDS - uxTaskGetStackHighWaterMark(NULL)) * sizeof(StackType_t);
    xTaskNotifyGive(main_task);
    vTaskSuspend(NULL);
}

static void replay_task(void *arg)
{
    static const uint8_t seed[32] = {"recon replay: no secret is made"};   /* TEST ONLY */
    static unsigned char pool[24 * 1024];   /* Mbed TLS's memory, as the client gives it (src/tls/pool.c) */
    char line[200];
    (void)arg;
    mbedtls_memory_buffer_alloc_init(pool, sizeof pool);
    iotc_test_entropy_seed(seed, sizeof seed);
    if (psa_crypto_init() != PSA_SUCCESS) {
        say("recon replay: PSA Crypto didn't start\n");
        board_exit(1);
    }
    hooks = (recon_hooks_t){&lic, recon_psa_hash, valid, recon_psa_verify, send, apply, read_record, write_record,
                            random_bytes, NULL, NULL};
    size_t len = (size_t)(recon_trace_end - recon_trace);
    if (!recon_cbor_check(recon_trace, len)) {
        say("recon replay: the trace isn't deterministic CBOR\n");
        board_exit(1);
    }
    (void)recon_cbor_array((recon_span_t){recon_trace, len}, &count, &first);
    main_task = xTaskGetCurrentTaskHandle();
    if (xTaskCreate(device_task, "device", STACK_WORDS, NULL, tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
        say("recon replay: no task\n");
        board_exit(1);
    }
    (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (failure != NULL) {
        snprintf(line, sizeof line, "recon replay: FAIL at operation %lu of device %lu: %s\n", op_no, devices,
                 failure);
        say(line);
        board_exit(1);
    }
    snprintf(line, sizeof line,
             "recon replay: PASS %lu operations, %lu devices, %lu messages, %lu writes, %lu schema checks,"
             " %lu edits (%lu taken); stack %lu B, %lu ms\n",
             (unsigned long)count, devices, sends, writes, valids, edits, edits_ok, stack, ms);
    say(line);
    board_exit(0);
}

int main(void)
{
    if (xTaskCreate(replay_task, "replay", 1024, NULL, tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
        return 1;
    }
    vTaskStartScheduler();
    return 2;
}
