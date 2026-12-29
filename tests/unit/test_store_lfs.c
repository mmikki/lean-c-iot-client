/* The PAL's store on LittleFS (iotc_store_lfs.h; api-design.md, section
 * 24.3), on a simulated STM32C5 flash: what it keeps, and that a power
 * loss at any program or erase leaves every record old or new, never a
 * mix, with the store still working. */
#include <stdio.h>
#include <string.h>

#include "iotc_store_lfs.h"
#include "sim_flash.h"
#include "unity.h"

static sim_flash_t flash;
static iotc_store_lfs_t store;

void setUp(void)
{
    sim_flash_init(&flash);
}

void tearDown(void)
{
}

static void mount(void)
{
    bool formatted = false;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_store_lfs_mount(&store, &flash.flash, &formatted));
}

static iotc_status_t write1(const char *name, const uint8_t *data, size_t len)
{
    const iotc_blob_t part = { data, len };

    return iotc_store_lfs_write(&store, name, &part, 1);
}

/* --- What it keeps ----------------------------------------------------------------------- */

static void test_a_new_flash_is_formatted_once(void)
{
    bool formatted = false;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_store_lfs_mount(&store, &flash.flash, &formatted));
    TEST_ASSERT_TRUE(formatted);
    iotc_store_lfs_unmount(&store);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_store_lfs_mount(&store, &flash.flash, &formatted));
    TEST_ASSERT_FALSE(formatted);
    TEST_ASSERT_EQUAL_INT64(0, flash.misuse);
}

static void test_records_are_written_whole_read_in_parts_and_kept_across_a_restart(void)
{
    const iotc_blob_t parts[2] = { { (const uint8_t *)"head", 4 }, { (const uint8_t *)"body", 4 } };
    uint8_t buf[16];
    size_t len = 0;

    mount();
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, iotc_store_lfs_read(&store, "mqtt", buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_store_lfs_write(&store, "mqtt", parts, 2));
    iotc_store_lfs_unmount(&store);
    mount();   /* a restart */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_store_lfs_read(&store, "mqtt", buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_size_t(8, len);
    TEST_ASSERT_EQUAL_MEMORY("headbody", buf, 8);
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_store_lfs_read(&store, "mqtt", buf, 4, &len));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_store_lfs_read_at(&store, "mqtt", 4, buf, 3, &len));
    TEST_ASSERT_EQUAL_size_t(3, len);
    TEST_ASSERT_EQUAL_MEMORY("bod", buf, 3);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_store_lfs_read_at(&store, "mqtt", 6, buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_size_t(2, len);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_store_lfs_read_at(&store, "mqtt", 20, buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_size_t(0, len);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, write1("mqtt", (const uint8_t *)"new", 3));   /* replaced, not appended */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_store_lfs_read(&store, "mqtt", buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_size_t(3, len);
    iotc_store_lfs_erase(&store, "mqtt");
    iotc_store_lfs_erase(&store, "mqtt");   /* none: nothing */
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, iotc_store_lfs_read(&store, "mqtt", buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_INT64(0, flash.misuse);
}

static void test_names_that_would_be_paths_are_refused(void)
{
    uint8_t buf[4];
    size_t len = 0;

    mount();
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, write1("../mqtt", (const uint8_t *)"x", 1));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, write1("a/b", (const uint8_t *)"x", 1));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, write1("mqtt.t", (const uint8_t *)"x", 1));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, write1("", (const uint8_t *)"x", 1));
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, iotc_store_lfs_read(&store, "../mqtt", buf, sizeof(buf), &len));
}

/* A flash that fails leaves the store without records, and is not
 * formatted: what it holds is there once it works again. */
static void test_a_flash_that_fails_is_left_as_it_is(void)
{
    bool formatted = true;
    uint8_t buf[8];
    size_t len = 0;

    mount();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, write1("mqtt", (const uint8_t *)"kept", 4));
    iotc_store_lfs_unmount(&store);
    flash.off = true;
    TEST_ASSERT_EQUAL_INT(IOTC_E_INTERNAL, iotc_store_lfs_mount(&store, &flash.flash, &formatted));
    TEST_ASSERT_FALSE(formatted);
    TEST_ASSERT_EQUAL_INT(LFS_ERR_IO, store.error);
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, iotc_store_lfs_read(&store, "mqtt", buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, write1("mqtt", (const uint8_t *)"lost", 4));

    sim_flash_power_on(&flash);
    mount();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_store_lfs_read(&store, "mqtt", buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_MEMORY("kept", buf, 4);
}

static void test_without_a_mount_there_are_no_records(void)
{
    uint8_t buf[4];
    size_t len = 0;

    memset(&store, 0, sizeof(store));
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, iotc_store_lfs_read(&store, "mqtt", buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, iotc_store_lfs_read_at(&store, "mqtt", 0, buf, 1, &len));
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, write1("mqtt", (const uint8_t *)"x", 1));
    iotc_store_lfs_erase(&store, "mqtt");
    TEST_ASSERT_EQUAL_INT(-1, iotc_store_lfs_used(&store));
}

/* Full is where a write's name lands: records this small live in
 * LittleFS's metadata, and one pair can be full while another has room.
 * So: once new records are refused, every record is rewritten, and each
 * rewrite is either taken whole or refused with the old record kept. */
static void test_a_full_store_refuses_a_write_and_keeps_the_old_record(void)
{
    static uint8_t big[1000];
    uint8_t buf[sizeof(big)];
    size_t len = 0;
    char name[16];
    int n = 0;
    int refused = 0;
    iotc_status_t status;

    mount();
    memset(big, 'a', sizeof(big));
    /* Full: three new records refused in a row. A refused write frees
     * what it took, so one may fit after it. */
    for (int in_row = 0; n < 1000 && in_row < 3;) {
        (void)snprintf(name, sizeof(name), "r%d", n);
        status = write1(name, big, sizeof(big));
        TEST_ASSERT_TRUE(status == IOTC_OK || status == IOTC_E_FULL);
        in_row = status == IOTC_OK ? 0 : in_row + 1;
        n += status == IOTC_OK ? 1 : 0;
    }
    TEST_ASSERT_TRUE(n > 20);
    memset(big, 'b', sizeof(big));
    for (int k = 0; k < n; k++) {
        (void)snprintf(name, sizeof(name), "r%d", k);
        status = write1(name, big, sizeof(big));
        TEST_ASSERT_TRUE_MESSAGE(status == IOTC_OK || status == IOTC_E_FULL, name);
        refused += status == IOTC_E_FULL ? 1 : 0;
        TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_OK, iotc_store_lfs_read(&store, name, buf, sizeof(buf), &len), name);
        TEST_ASSERT_EQUAL_size_t(sizeof(big), len);
        TEST_ASSERT_EACH_EQUAL_UINT8_MESSAGE(status == IOTC_OK ? 'b' : 'a', buf, sizeof(buf), name);   /* whole */
    }
    TEST_ASSERT_TRUE(refused > 0);
    /* Room again, and the store goes on. */
    for (int k = 0; k < n; k += 2) {
        (void)snprintf(name, sizeof(name), "r%d", k);
        iotc_store_lfs_erase(&store, name);
    }
    memset(big, 'c', sizeof(big));
    for (int k = 1; k < n; k += 2) {
        (void)snprintf(name, sizeof(name), "r%d", k);
        TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_OK, write1(name, big, sizeof(big)), name);
    }
    TEST_ASSERT_EQUAL_INT64(0, flash.misuse);
}

/* The defaults' records at their largest: reconciliation's counters, 16
 * domains of 512 B with their 88 B header and 32 audit events; the
 * registration's mqtt and 4 application domains of 512 B with their 16 B
 * header (debug isn't kept). Each rewritten twice, as copy-on-write needs
 * room for the new beside the old: in the store's 32 pages, with half to
 * spare. */
static void test_the_defaults_records_at_their_largest_take_at_most_half_the_store(void)
{
    static uint8_t buf[600];
    char name[16];
    long used = 0;

    mount();
    memset(buf, 0x5a, sizeof(buf));
    for (int round = 0; round < 3; round++) {
        TEST_ASSERT_EQUAL_INT(IOTC_OK, write1("recon_c", buf, 16));
        for (int d = 0; d < 16; d++) {
            (void)snprintf(name, sizeof(name), "recon_d%d", d);
            TEST_ASSERT_EQUAL_INT(IOTC_OK, write1(name, buf, 88 + 512));
        }
        for (int e = 0; e < 32; e++) {
            (void)snprintf(name, sizeof(name), "recon_e%d", e);
            TEST_ASSERT_EQUAL_INT(IOTC_OK, write1(name, buf, 104));
        }
        for (int d = 0; d < 5; d++) {
            (void)snprintf(name, sizeof(name), d == 0 ? "mqtt" : "app%d", d);
            TEST_ASSERT_EQUAL_INT(IOTC_OK, write1(name, buf, 16 + 512));
        }
        long now = iotc_store_lfs_used(&store);

        used = now > used ? now : used;
    }
    printf("the defaults' records at their largest: %ld of %u pages\n", used, (unsigned)SIM_FLASH_PAGES);
    TEST_ASSERT_TRUE(used >= 1 && used <= (long)SIM_FLASH_PAGES / 2);
    TEST_ASSERT_EQUAL_INT64(0, flash.misuse);
}

/* --- Power cut at every operation -------------------------------------------------------------- */

/* A scenario as the modules write: reconciliation's counters, 16 domains
 * of up to 600 B with their headers, 32 audit events, and a registration
 * domain, rewritten round after round, so LittleFS compacts and moves its
 * metadata. Each version of a record is told apart by its first bytes. */
#define RECORDS 50
#ifndef ROUNDS
#define ROUNDS 6   /* 3 under the sanitizers (CMakeLists.txt): their run is slower */
#endif

typedef struct {
    char name[16];
    int committed;      /* the version last written, -1 none */
} record_t;

static record_t records[RECORDS];

static size_t size_of(int r)
{
    return r == 0 ? 16U : r <= 16 ? 88U + 512U : r <= 48 ? 104U : 900U;
}

static void content(int r, int version, uint8_t *buf)
{
    size_t len = size_of(r);

    for (size_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)(r * 31 + version * 7 + (int)i);
    }
    buf[0] = (uint8_t)r;
    buf[1] = (uint8_t)version;
}

static void names(void)
{
    for (int r = 0; r < RECORDS; r++) {
        if (r == 0) {
            (void)snprintf(records[r].name, sizeof(records[r].name), "recon_c");
        } else if (r <= 16) {
            (void)snprintf(records[r].name, sizeof(records[r].name), "recon_d%d", r - 1);
        } else if (r <= 48) {
            (void)snprintf(records[r].name, sizeof(records[r].name), "recon_e%d", r - 17);
        } else {
            (void)snprintf(records[r].name, sizeof(records[r].name), "mqtt");
        }
        records[r].committed = -1;
    }
}

/* The scenario's writes in order: step k writes which record, at which
 * version, or erases it (version -1). */
typedef struct {
    int r;
    int version;
} step_t;

static step_t steps[2000];
static int n_steps;

static void plan(void)
{
    n_steps = 0;
    for (int round = 0; round < ROUNDS; round++) {
        steps[n_steps++] = (step_t){ 0, round };
        for (int d = 1; d <= 16; d++) {
            if ((round + d) % 3 == 0 || round == 0) {
                steps[n_steps++] = (step_t){ 17 + (round * 16 + d) % 32, round };   /* the event first */
                steps[n_steps++] = (step_t){ d, round };
            }
        }
        if (round % 4 == 1) {
            steps[n_steps++] = (step_t){ 49, round };
        }
        if (round % 5 == 4) {
            steps[n_steps++] = (step_t){ 17 + round % 32, -1 };   /* an event voided */
        }
    }
}

/* One step of the scenario: false if the power went in it. */
static bool run(int k)
{
    static uint8_t buf[1024];
    const step_t *st = &steps[k];

    if (st->version < 0) {
        iotc_store_lfs_erase(&store, records[st->r].name);
        if (flash.off) {
            return false;
        }
        records[st->r].committed = -1;
        return true;
    }
    content(st->r, st->version, buf);
    iotc_status_t status = write1(records[st->r].name, buf, size_of(st->r));
    if (flash.off) {
        return false;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_OK, status, records[st->r].name);
    records[st->r].committed = st->version;
    return true;
}

/* All that a step changes: the flash, the mounted store and what is
 * committed. A copy put back is the same state, bit for bit: the store has
 * no memory outside its struct (LFS_NO_MALLOC), and its pointers into
 * itself hold, as it goes back to where it was. */
typedef struct {
    sim_flash_t flash;
    iotc_store_lfs_t store;
    record_t records[RECORDS];
} state_t;

static void save(state_t *s)
{
    s->flash = flash;
    s->store = store;
    memcpy(s->records, records, sizeof(records));
}

static void restore(const state_t *s)
{
    flash = s->flash;
    store = s->store;
    memcpy(records, s->records, sizeof(records));
}

/* After the restart: every record as committed, but the one the cut was
 * writing, which is old or new. */
static void check_records(int cut_step)
{
    static uint8_t buf[1024];
    static uint8_t want[1024];
    char where[64];

    for (int r = 0; r < RECORDS; r++) {
        size_t len = 0;
        iotc_status_t status = iotc_store_lfs_read(&store, records[r].name, buf, sizeof(buf), &len);
        int found = -2;   /* none */

        (void)snprintf(where, sizeof(where), "%.30s, the cut at step %d", records[r].name, cut_step);
        if (status == IOTC_OK) {
            TEST_ASSERT_EQUAL_size_t_MESSAGE(size_of(r), len, where);
            found = buf[1];
            content(r, found, want);
            TEST_ASSERT_EQUAL_MEMORY_MESSAGE(want, buf, len, where);   /* whole, never a mix */
        } else {
            TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_E_NOT_FOUND, status, where);
            found = -1;
        }
        bool in_flight = cut_step < n_steps && steps[cut_step].r == r;
        if (in_flight && found != records[r].committed) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(steps[cut_step].version, found, where);   /* the new one */
            records[r].committed = found;
        } else {
            TEST_ASSERT_EQUAL_INT_MESSAGE(records[r].committed, found, where);
        }
    }
}

/* The power goes at operation at, which is in step k; then the restart. */
static void cut_once(sim_cut_t cut, long at, int k)
{
    bool formatted = false;
    char where[64];
    uint8_t buf[16];

    (void)snprintf(where, sizeof(where), "the cut at operation %ld, step %d", at, k);
    flash.cut_at = at;
    flash.cut = cut;
    TEST_ASSERT_FALSE_MESSAGE(run(k), where);

    sim_flash_power_on(&flash);   /* the restart */
    TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_OK, iotc_store_lfs_mount(&store, &flash.flash, &formatted), where);
    TEST_ASSERT_FALSE_MESSAGE(formatted, where);   /* nothing lost */
    check_records(k);
    /* It goes on: it takes a write. */
    content(0, 99, buf);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, write1("recon_c", buf, size_of(0)));
    TEST_ASSERT_EQUAL_INT64_MESSAGE(0, flash.misuse, "a program or erase the chip would refuse");
}

/* The scenario, with a cut at each of its operations. Each step is run
 * without a cut first, to count its operations, then again from the state
 * before it for each of them, not the whole scenario from its start. */
static void cut_everywhere(sim_cut_t cut)
{
    static state_t before, after;
    long cuts = 0;

    names();
    plan();
    mount();
    sim_flash_power_on(&flash);
    for (int k = 0; k < n_steps; k++) {
        save(&before);
        TEST_ASSERT_TRUE(run(k));
        save(&after);
        for (long at = before.flash.ops + 1; at <= after.flash.ops; at++) {
            restore(&before);
            cut_once(cut, at, k);
            cuts++;
        }
        restore(&after);
    }
    printf("the scenario: %ld operations, %ld erases\n", flash.ops, flash.erases);
    TEST_ASSERT_TRUE(flash.ops > 50L * ROUNDS);
    TEST_ASSERT_TRUE(flash.erases > ROUNDS + 5L);   /* it compacted and moved: 17 in 6 rounds, 11 in 3 */
    TEST_ASSERT_EQUAL_INT64(flash.ops, cuts);
}

static void test_a_cut_before_any_operation_leaves_each_record_old_or_new(void)
{
    cut_everywhere(SIM_CUT_BEFORE);
}

static void test_a_cut_program_left_erased_leaves_each_record_old_or_new(void)
{
    cut_everywhere(SIM_CUT_DURING_OLD);
}

static void test_a_cut_program_left_written_leaves_each_record_old_or_new(void)
{
    cut_everywhere(SIM_CUT_DURING_NEW);
}

static void test_a_cut_program_left_unreadable_leaves_each_record_old_or_new(void)
{
    cut_everywhere(SIM_CUT_DURING_BAD);
}

static void test_a_cut_after_any_operation_leaves_each_record_old_or_new(void)
{
    cut_everywhere(SIM_CUT_AFTER);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_new_flash_is_formatted_once);
    RUN_TEST(test_records_are_written_whole_read_in_parts_and_kept_across_a_restart);
    RUN_TEST(test_names_that_would_be_paths_are_refused);
    RUN_TEST(test_without_a_mount_there_are_no_records);
    RUN_TEST(test_a_flash_that_fails_is_left_as_it_is);
    RUN_TEST(test_a_full_store_refuses_a_write_and_keeps_the_old_record);
    RUN_TEST(test_the_defaults_records_at_their_largest_take_at_most_half_the_store);
    RUN_TEST(test_a_cut_before_any_operation_leaves_each_record_old_or_new);
    RUN_TEST(test_a_cut_program_left_erased_leaves_each_record_old_or_new);
    RUN_TEST(test_a_cut_program_left_written_leaves_each_record_old_or_new);
    RUN_TEST(test_a_cut_program_left_unreadable_leaves_each_record_old_or_new);
    RUN_TEST(test_a_cut_after_any_operation_leaves_each_record_old_or_new);
    return UNITY_END();
}
