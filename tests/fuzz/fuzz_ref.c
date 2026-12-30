/*
 * What the reference applications read (app/) under libFuzzer (SEC-1): from
 * the network, maintenance orders, commands, the pieces of an update and the
 * answers to the monitor's checks; from storage, the records of the last
 * orders, of the monitor and of an update, and the boot loader's state; and
 * from tools, RAUC's settings and what it said; and a site gateway's two
 * configuration domains, as the cloud sends them. The first byte says which,
 * the rest is what is read. Seeds: seeds_ref.py.
 *
 * Beyond the sanitizers, it checks what each promises: a name taken is one
 * that may go into an address, a record read is written the same, and a
 * piece taken fits.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fake_pal.h"
#include "iotc/iotc_json.h"
#include "recon_cbor.h"
#include "ref_commands.h"
#include "ref_fetch.h"
#include "ref_maint.h"
#include "ref_monitor.h"
#include "ref_site.h"
#include "update_rules.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void fail(int line)
{
    fprintf(stderr, "fuzz_ref.c:%d: a promise broken\n", line);
    __builtin_trap();
}
#define check(ok) ((ok) ? (void)0 : fail(__LINE__))

static iotc_pal_t pal;

/* An order; "last" is an ID done before, and one twice is done once. */
static void order(const uint8_t *p, size_t len, bool updates)
{
    ref_maint_t m;
    ref_order_t o;

    fake_pal_init(&pal);
    (void)ref_maint_start(&m, &pal);
    memcpy(m.last, "last", 5);
    memcpy(m.before[0], "last", 5);
    m.updates = updates;
    o = ref_maint_order(&m, p, len, false, 1);
    check(m.asked == (o == REF_ORDER_RESTART) && m.update == (o == REF_ORDER_UPDATE));
    if (m.asked) {
        check(ref_name_ok(m.next, strlen(m.next)) && strcmp(m.next, "last") != 0);
    }
    if (m.update) {
        check(updates && ref_name_ok(m.update_id, strlen(m.update_id)) && ref_name_ok(m.version, strlen(m.version)));
    }
    if (m.asked || m.update) {
        check(ref_maint_order(&m, p, len, false, 2) == REF_ORDER_DONE);
    }
    check(ref_maint_order(&m, p, len, true, 3) == REF_ORDER_RETAINED);
}

static bool switched(void *ctx, bool on)
{
    (void)on;
    ++*(unsigned *)ctx;
    return true;
}

/* A command, and again: what changes something is done once, but for off, the
 * safe state, and the second reply is the first one's. */
static void command(const uint8_t *p, size_t len)
{
    static ref_commands_t g;
    unsigned times = 0;
    const ref_io_t led = { NULL, NULL, NULL, switched, &times };
    char out[REF_REPLY_MAX], again[REF_REPLY_MAX];
    size_t n = 0, n2 = 0;
    ref_cmd_t c, c2;
    iotc_json_t j;
    bool on = false;

    ref_commands_start(&g, 0);
    c = ref_command(&g, p, len, false, UINT32_MAX, &led, out, sizeof out, &n);
    check(n > 0U && n < sizeof out && iotc_json_parse(&j, out, n) == IOTC_OK);
    c2 = ref_command(&g, p, len, false, UINT32_MAX, &led, again, sizeof again, &n2);
    check(n2 == n && memcmp(out, again, n) == 0);
    check(times == 0U || (c == REF_CMD_LED && iotc_json_get_bool(&j, "on", &on) == IOTC_OK));
    check(c2 == (c == REF_CMD_LED && on ? REF_CMD_AGAIN : c) && times == (c != REF_CMD_LED ? 0U : on ? 1U : 2U));
    check(ref_command(&g, p, len, true, UINT32_MAX, &led, out, sizeof out, &n) == REF_CMD_RETAINED && n == 0U);
}

/* How far the download has got (2 bytes), the piece's length (2), its topic. */
static void piece(const uint8_t *p, size_t len)
{
    ref_fetch_t f;
    uint32_t next = 0;
    size_t n;
    ref_piece_t got;

    if (len < 4U) {
        return;
    }
    ref_fetch_start(&f, "c2d/SX100-000300/fw", "1.3.0", 'B', 512, 40000, 1000);
    f.at = ((uint32_t)p[0] << 8 | p[1]) % (f.room + 1U);
    n = (size_t)p[2] << 8 | p[3];
    check(ref_fetch_look(&f, 1000, true, &next) == REF_FETCH_ASK);
    got = ref_fetch_answer(&f, p + 4, len - 4U, n);
    if (got == REF_PIECE_NEXT || got == REF_PIECE_LAST) {
        check(n <= f.piece && f.at + n <= f.room);
        ref_fetch_taken(&f, (uint32_t)n, 1000);
        check(f.at <= f.room && f.active == (got == REF_PIECE_NEXT));
    }
}

static void monitor(const uint8_t *p, size_t len)
{
    ref_check_state_t c;
    ref_monitor_rec_t r, again;

    ref_check_start(&c, 60, 0);
    memcpy(c.id, "5f3a90c1", sizeof c.id);
    if (ref_check_answer(&c, p, len, false)) {
        check(!ref_check_answer(&c, p, len, false));   /* once */
    }
    if (ref_monitor_read(&r, (const char *)p, len)) {
        char text[REF_MONITOR_TEXT_MAX];
        size_t n = ref_monitor_write(&r, text, sizeof text);

        check(n != 0U && ref_monitor_read(&again, text, n));
        check(again.restarts == r.restarts && again.silent_s == r.silent_s);
    }
}

static void request(const uint8_t *p, size_t len)
{
    char id[UPD_NAME_MAX + 1U] = "", version[UPD_NAME_MAX + 1U] = "";

    if (upd_request((const char *)p, len, id, version) == UPD_ASK_INSTALL) {
        check(id[0] != '\0' && upd_version_ok(version, strlen(version)) && version[0] != '-');
        check(strstr(version, "..") == NULL && strpbrk(version, "/ \n") == NULL && strpbrk(id, "/ \n") == NULL);
    }
}

static void record(const uint8_t *p, size_t len)
{
    upd_record_t r, again;

    if (upd_record_read(&r, (const char *)p, len) && memchr(p, '\0', len) == NULL) {
        char text[UPD_TEXT_MAX];
        size_t n = upd_record_write(&r, text, sizeof text);

        check(n == len && memcmp(text, p, n) == 0);
        check(upd_record_read(&again, text, n) && again.state == r.state && strcmp(again.id, r.id) == 0);
        (void)upd_at_start(&again, 'A', "6a1c8a52-6f0e-4b8f-9d5e-0c7a4f0f9a11");
        check(upd_record_write(&again, text, sizeof text) != 0U);
    }
}

/* Files read whole, with a terminator: exactly as long as they are. */
static void text_file(const uint8_t *p, size_t len)
{
    char *text = malloc(len + 1U);
    char out[16];

    if (text == NULL) {
        return;
    }
    memcpy(text, p, len);
    text[len] = '\0';
    if (upd_ini_get(text, "update", "version", out, sizeof out)) {
        check(memchr(out, '\0', sizeof out) != NULL && out[0] != '\0' && strchr(out, '\n') == NULL);
    }
    check(upd_version_cmp(text, text) == 0);
    check(upd_version_cmp(text, "1.2.3") == -upd_version_cmp("1.2.3", text));
    (void)ref_fetch_version_ok(text);
    check(upd_why(text) == UPD_REFUSED || upd_why(text) == UPD_FAILED);
    free(text);
}

static void stored(const uint8_t *p, size_t len)
{
    ref_maint_t m;

    fake_pal_init(&pal);
    fake_pal_put_record(&pal, REF_MAINT_RECORD, p, len < FAKE_PAL_RECORD ? len : FAKE_PAL_RECORD);
    if (ref_maint_start(&m, &pal)) {
        check(ref_name_ok(m.last, strlen(m.last)));
        check(!ref_maint_start(&m, &pal));   /* said once */
    }
    check(m.last[0] == '\0' || ref_name_ok(m.last, strlen(m.last)));
}

/* The orders' record: what is read is within its limits, and a restart is
 * refused or written so that the next start reads the same. */
static void stored_orders(const uint8_t *p, size_t len)
{
    static const char json[] = "{\"op\":\"restart\",\"id\":\"new-one-that-nobody-has-used\"}";
    ref_maint_t m, next;
    bool kept = false;

    fake_pal_init(&pal);
    fake_pal_put_record(&pal, REF_ORDERS_RECORD, p, len < FAKE_PAL_RECORD ? len : FAKE_PAL_RECORD);
    (void)ref_maint_start(&m, &pal);
    check(m.restarts.used <= REF_MAINT_BURST && m.updated.used <= REF_MAINT_BURST);
    for (size_t i = 0; i < REF_ORDERS_MAX; i++) {
        check(m.before[i][0] == '\0' || ref_name_ok(m.before[i], strlen(m.before[i])));
    }
    if (ref_maint_order(&m, (const uint8_t *)json, sizeof json - 1U, false, 0) == REF_ORDER_RESTART) {
        check(ref_maint_done(&m, &pal, false, 0, &kept) && kept);
        (void)ref_maint_start(&next, &pal);
        check(memcmp(next.before, m.before, sizeof m.before) == 0 && next.restarts.used == m.restarts.used);
        check(next.updated.used == m.updated.used && strcmp(next.last, m.next) == 0);
    } else {
        check(m.restarts.used == REF_MAINT_BURST || strcmp(m.before[0], "") != 0);
    }
}

/* The device has checked the CBOR before the domain sees it (RCN-3). */
static void site(const uint8_t *p, size_t len)
{
    const recon_span_t map = { p, len };
    recon_span_t v;
    uint64_t n = 0;

    if (!recon_cbor_check(p, len)) {
        return;
    }
    if (ref_site_list_ok(p, len, "GW-0001") && len > 1U) {
        check(recon_cbor_get(map, "gateways", &v) && recon_cbor_map(v, &n, &v) && n >= 1U && n <= 8U);
        check(!ref_site_list_ok(p, len, "site") && !ref_site_readings_ok(p, len));
    }
    if (ref_site_readings_ok(p, len) && len > 1U) {
        check(recon_cbor_get(map, "topics", &v) && recon_cbor_map(v, &n, &v) && n >= 1U && n <= 64U);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    const uint8_t *p = data + 1;

    if (size == 0U) {
        return 0;
    }
    size--;
    if (data[0] == (uint8_t)'G') {   /* since the corpus grew with 9 kinds: it keeps its meaning */
        site(p, size);
        return 0;
    }
    if (data[0] == (uint8_t)'O') {
        stored_orders(p, size);
        return 0;
    }
    switch (data[0] % 9U) {
    case 0: order(p, size, false); break;
    case 1: order(p, size, true); break;
    case 2: command(p, size); break;
    case 3: piece(p, size); break;
    case 4: monitor(p, size); break;
    case 5: request(p, size); break;
    case 6: record(p, size); break;
    case 7: text_file(p, size); break;
    default:
        stored(p, size);
        (void)upd_boot_state_ok((const char *)p, size, 'A');
        (void)upd_boot_state_ok((const char *)p, size, 'B');
        break;
    }
    return 0;
}
