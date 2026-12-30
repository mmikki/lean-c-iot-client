/*
 * The reference applications' maintenance orders (app/ref_maint.h): which
 * order restarts the device and which doesn't, the last one done across a
 * restart, damaged storage, and storage that fails. And how often each kind is
 * done, whatever its ID, also across restarts (CMD-3).
 */
#include <stdio.h>
#include <string.h>

#include "fake_pal.h"
#include "ref_maint.h"
#include "unity.h"

static iotc_pal_t pal;
static ref_maint_t m;
static uint32_t now_s;   /* since the start */

void setUp(void)
{
    fake_pal_init(&pal);
    now_s = 0;
    TEST_ASSERT_FALSE(ref_maint_start(&m, &pal));
}

void tearDown(void)
{
}

static ref_order_t order(const char *json)
{
    return ref_maint_order(&m, (const uint8_t *)json, strlen(json), false, now_s);
}

/* An order to restart with this ID. */
static ref_order_t restart(const char *id)
{
    char json[80];

    (void)snprintf(json, sizeof(json), "{\"op\":\"restart\",\"id\":\"%s\"}", id);
    return order(json);
}

static ref_order_t update(const char *id)
{
    char json[80];

    (void)snprintf(json, sizeof(json), "{\"op\":\"update\",\"id\":\"%s\",\"version\":\"1.3.0\"}", id);
    return order(json);
}

/* The order is stored, and the device may restart. */
static void done(bool mark)
{
    bool kept = false;

    TEST_ASSERT_TRUE(ref_maint_done(&m, &pal, mark, now_s, &kept));
    TEST_ASSERT_TRUE(kept);
}

static bool start(void)
{
    now_s = 0;
    return ref_maint_start(&m, &pal);
}

static void write_record(const char *name, const void *data, size_t len)
{
    const iotc_blob_t part = { data, len };

    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_store_write(&pal, name, &part, 1));
}

static void test_a_new_device_has_done_no_order(void)
{
    TEST_ASSERT_EQUAL_STRING("", m.last);
    TEST_ASSERT_FALSE(m.asked);
    TEST_ASSERT_EQUAL_UINT(0, pal.store.writes);
}

static void test_an_order_to_restart_is_noted(void)
{
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, order("{\"op\":\"restart\",\"id\":\"r-17\"}"));
    TEST_ASSERT_TRUE(m.asked);
    TEST_ASSERT_EQUAL_STRING("r-17", m.next);
    TEST_ASSERT_EQUAL_STRING("", m.last);
    TEST_ASSERT_EQUAL_UINT(0, pal.store.writes);   /* the handler only notes it */
}

static void test_another_order_while_one_is_under_way_is_not_taken(void)
{
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, order("{\"op\":\"restart\",\"id\":\"r-17\"}"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, order("{\"op\":\"restart\",\"id\":\"r-17\"}"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, order("{\"op\":\"restart\",\"id\":\"r-18\"}"));
    TEST_ASSERT_EQUAL_STRING("r-17", m.next);
}

static void test_the_last_order_is_not_done_again_after_the_restart(void)
{
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, order("{\"op\":\"restart\",\"id\":\"r-17\"}"));
    done(true);

    TEST_ASSERT_TRUE(ref_maint_start(&m, &pal));    /* the first start since */
    TEST_ASSERT_EQUAL_STRING("r-17", m.last);
    TEST_ASSERT_FALSE(m.asked);
    TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, order("{\"op\":\"restart\",\"id\":\"r-17\"}"));
    TEST_ASSERT_FALSE(m.asked);

    TEST_ASSERT_FALSE(ref_maint_start(&m, &pal));   /* a later one, for another reason */
    TEST_ASSERT_EQUAL_STRING("r-17", m.last);
    TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, order("{\"op\":\"restart\",\"id\":\"r-17\"}"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, order("{\"op\":\"restart\",\"id\":\"r-1\"}"));   /* a part of it is another */
}

static void test_without_the_mark_the_start_says_nothing_and_writes_nothing(void)
{
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, order("{\"op\":\"restart\",\"id\":\"r-17\"}"));
    done(false);
    TEST_ASSERT_FALSE(ref_maint_start(&m, &pal));
    TEST_ASSERT_EQUAL_STRING("r-17", m.last);
    TEST_ASSERT_EQUAL_UINT(2, pal.store.writes);   /* the order, and the ones before it with the count */
}

static void test_a_retained_order_is_never_done(void)
{
    static const char json[] = "{\"op\":\"restart\",\"id\":\"r-17\"}";

    TEST_ASSERT_EQUAL_INT(REF_ORDER_RETAINED, ref_maint_order(&m, (const uint8_t *)json, strlen(json), true, now_s));
    TEST_ASSERT_FALSE(m.asked);
}

static void test_what_is_not_an_order_does_nothing(void)
{
    static const char *const malformed[] = {
        "", "restart", "[]", "{}", "{\"id\":\"r-17\"}", "{\"op\":1,\"id\":\"r-17\"}", "{\"op\":\"\",\"id\":\"r-17\"}",
        "{\"op\":\"restart\"}", "{\"op\":\"restart\",\"id\":17}", "{\"op\":\"restart\",\"id\":\"\"}",
        "{\"op\":\"restart\",\"id\":\"r 17\"}",
        "{\"op\":\"restart\",\"id\":\"0123456789012345678901234567890123\"}"
    };

    for (size_t i = 0; i < sizeof(malformed) / sizeof(malformed[0]); i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(REF_ORDER_MALFORMED, order(malformed[i]), malformed[i]);
    }
    TEST_ASSERT_EQUAL_INT(REF_ORDER_UNKNOWN, order("{\"op\":\"update\",\"id\":\"u-1\",\"version\":\"1.2.1\"}"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_UNKNOWN, order("{\"op\":\"restarT\",\"id\":\"r-17\"}"));
    TEST_ASSERT_FALSE(m.asked);
}

static void test_the_longest_id_is_kept_whole(void)
{
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, order("{\"op\":\"restart\",\"id\":\"01234567890123456789012345678901\"}"));
    done(true);
    TEST_ASSERT_TRUE(ref_maint_start(&m, &pal));
    TEST_ASSERT_EQUAL_STRING("01234567890123456789012345678901", m.last);
}

static void test_a_damaged_record_is_as_none(void)
{
    static const char *const damaged[] = { "\x01", "\x01\x01", "\x02\x01r-17", "\x01\x01r 17",
                                           "\001\001012345678901234567890123456789012" };

    for (size_t i = 0; i < sizeof(damaged) / sizeof(damaged[0]); i++) {
        write_record(REF_MAINT_RECORD, damaged[i], strlen(damaged[i]));
        TEST_ASSERT_FALSE(ref_maint_start(&m, &pal));
        TEST_ASSERT_EQUAL_STRING("", m.last);
        TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, order("{\"op\":\"restart\",\"id\":\"r-17\"}"));
    }
}

/* Without a count, restarting at once each time would be a loop without end. */
static void test_storage_that_fails_restarts_only_a_device_that_has_run_for_a_while(void)
{
    bool kept = true;

    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart("r-17"));
    done(true);
    pal.store.write_fails = IOTC_E_FULL;
    TEST_ASSERT_TRUE(start());   /* the mark can't be cleared */
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart("r-18"));
    now_s = REF_UNSTORED_S - 1U;
    TEST_ASSERT_FALSE(ref_maint_done(&m, &pal, true, now_s, &kept));
    TEST_ASSERT_FALSE(kept);
    TEST_ASSERT_FALSE(m.asked);

    now_s = REF_UNSTORED_S;
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart("r-18"));   /* not done, so the same one may come again */
    TEST_ASSERT_TRUE(ref_maint_done(&m, &pal, true, now_s, &kept));
    TEST_ASSERT_FALSE(kept);
    (void)start();
    TEST_ASSERT_EQUAL_STRING("r-17", m.last);

    pal.store.none = true;
    TEST_ASSERT_FALSE(start());
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart("r-19"));
    now_s = REF_UNSTORED_S;
    TEST_ASSERT_TRUE(ref_maint_done(&m, &pal, true, now_s, &kept));
    TEST_ASSERT_FALSE(kept);
}

/* The power fails between the two writes: the order wasn't done, so it is
 * taken when it comes again, but it is counted. The first one ever, and one
 * after others. */
static void test_a_power_cut_while_the_order_is_stored(void)
{
    static const char *const ids[] = { "r-1", "r-2" };

    for (size_t i = 0; i < 2; i++) {
        bool kept = true;

        TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart(ids[i]));
        pal.store.fail_at = pal.store.writes + 2U;
        (void)ref_maint_done(&m, &pal, false, now_s, &kept);
        TEST_ASSERT_FALSE(kept);
        TEST_ASSERT_FALSE(start());
        ref_maint_every(&m, 1);
        TEST_ASSERT_EQUAL_STRING(i == 0U ? "" : ids[0], m.last);
        TEST_ASSERT_EQUAL_STRING(m.last, m.before[0]);
        TEST_ASSERT_EQUAL_UINT32(1, m.restarts.used);
        TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart(ids[i]));
        done(false);
        (void)start();
        ref_maint_every(&m, 1);
        now_s = 100;
        TEST_ASSERT_EQUAL_STRING(ids[i], m.last);
        TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, restart(ids[i]));
        TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, restart(ids[0]));
    }
}

/* An order done by an older version, which keeps only the last one, is known
 * after the next one too. */
static void test_what_an_older_version_did_is_not_forgotten(void)
{
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart("new-1"));
    done(false);
    write_record(REF_MAINT_RECORD, "\x01\x00old-1", 7);
    (void)start();
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart("new-2"));
    done(false);
    (void)start();
    TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, restart("new-2"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, restart("old-1"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, restart("new-1"));
}

/* The last order's record is damaged: the others are known all the same. */
static void test_without_the_last_order_the_ones_before_it_are_known(void)
{
    static const char *const ids[] = { "a", "b", "c", "d" };

    ref_maint_every(&m, 1);
    for (size_t i = 0; i < 4; i++) {
        now_s = 100;
        TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart(ids[i]));
        done(false);
        (void)start();
        ref_maint_every(&m, 1);
    }
    write_record(REF_MAINT_RECORD, "\x07", 1);
    TEST_ASSERT_FALSE(start());
    for (size_t i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(REF_ORDER_DONE, restart(ids[i]), ids[i]);
    }
}

static void test_the_orders_before_the_last_are_known_too(void)
{
    static const char *const ids[] = { "a", "b", "c", "d", "e" };

    ref_maint_every(&m, 1);
    for (size_t i = 0; i < 5; i++) {
        now_s = 100;
        TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart(ids[i]));
        done(false);
        (void)start();
        ref_maint_every(&m, 1);
    }
    now_s = 100;
    for (size_t i = 5; i > 5U - REF_ORDERS_MAX; i--) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(REF_ORDER_DONE, restart(ids[i - 1U]), ids[i - 1U]);
    }
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart("a"));   /* the oldest is forgotten */
}

/* Each start is the device's restart: only its running time gives one back. */
static void test_restarts_are_limited_across_restarts_whatever_their_ids(void)
{
    char id[8];

    for (unsigned i = 0; i < 100; i++) {
        (void)snprintf(id, sizeof(id), "r-%u", i);
        now_s = 60;
        if (i < REF_MAINT_BURST) {
            TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart(id));
            done(false);
            (void)start();
        } else {
            TEST_ASSERT_EQUAL_INT(REF_ORDER_TOO_OFTEN, restart(id));
            TEST_ASSERT_FALSE(m.asked);
        }
    }
    TEST_ASSERT_EQUAL_UINT(2U * REF_MAINT_BURST, pal.store.writes);   /* a refusal writes nothing */
    now_s = REF_RESTART_EVERY_S - 1U;
    TEST_ASSERT_EQUAL_INT(REF_ORDER_TOO_OFTEN, restart("later"));
    now_s = REF_RESTART_EVERY_S;
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart("later"));
    done(false);
    (void)start();
    TEST_ASSERT_EQUAL_INT(REF_ORDER_TOO_OFTEN, restart("again"));
    now_s = 100U * REF_RESTART_EVERY_S;   /* and after a quiet time, all of them */
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart("again"));
    done(false);
    (void)start();
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart("and-again"));
}

/* Somebody who orders restarts without end can't keep out a repair. */
static void test_restarts_and_updates_have_a_limit_each(void)
{
    char id[8];

    m.updates = true;
    for (unsigned i = 0; i < REF_MAINT_BURST; i++) {
        (void)snprintf(id, sizeof(id), "u-%u", i);
        TEST_ASSERT_EQUAL_INT(REF_ORDER_UPDATE, update(id));
        TEST_ASSERT_EQUAL_INT(IOTC_OK, ref_maint_taken(&m, &pal, now_s));
    }
    TEST_ASSERT_EQUAL_INT(REF_ORDER_TOO_OFTEN, update("u-9"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart("r-1"));
    done(false);
    (void)start();
    m.updates = true;
    now_s = REF_UPDATE_EVERY_S - 1U;
    TEST_ASSERT_EQUAL_INT(REF_ORDER_TOO_OFTEN, update("u-9"));
    now_s = REF_UPDATE_EVERY_S;
    TEST_ASSERT_EQUAL_INT(REF_ORDER_UPDATE, update("u-9"));
}

static void test_an_update_that_is_not_taken_is_not_counted(void)
{
    m.updates = true;
    for (int i = 0; i < 10; i++) {
        TEST_ASSERT_EQUAL_INT(REF_ORDER_UPDATE, update("u-1"));
        m.update = false;   /* the installer was busy */
    }
}

/* The update was counted when it was taken. */
static void test_an_updates_restart_is_always_done_and_not_counted(void)
{
    bool kept = false;

    m.updates = true;
    TEST_ASSERT_EQUAL_INT(REF_ORDER_UPDATE, update("u-1"));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, ref_maint_taken(&m, &pal, now_s));
    ref_maint_restart(&m, "u-1");
    TEST_ASSERT_TRUE(m.asked);
    done(true);
    TEST_ASSERT_TRUE(start());
    TEST_ASSERT_EQUAL_STRING("u-1", m.last);
    for (unsigned i = 0; i < REF_MAINT_BURST; i++) {
        TEST_ASSERT_TRUE(ref_limit_take(&m.restarts, &m.restart_rule, now_s));
    }
    pal.store.write_fails = IOTC_E_FULL;
    ref_maint_restart(&m, "0123456789012345678901234567890123456789");   /* cut: an ID is never longer */
    TEST_ASSERT_EQUAL_STRING("01234567890123456789012345678901", m.next);
    TEST_ASSERT_TRUE(ref_maint_done(&m, &pal, true, now_s, &kept));
    TEST_ASSERT_FALSE(kept);
}

/* Closed when it can't be read, and time opens it. */
static void test_a_damaged_record_of_the_orders_counts_as_used_up(void)
{
    static const char large[400] = "\x01";
    static const struct {
        const char *bytes;
        size_t len;
    } damaged[] = {
        { large, sizeof(large) },      /* can't be read */
        { "\x01\x00", 2 },             /* cut */
        { "\x02\x00\x00", 3 },         /* another version */
        { "\x01\x04\x00", 3 },         /* more than the burst */
        { "\x01\x00\x04", 3 },
        { "\x01\x00\x00r-1", 6 },      /* no space before it */
        { "\x01\x00\x00 r-1 ", 8 },    /* an empty one */
        { "\x01\x00\x00 r-1 r/2", 11 },
        { "\x01\x00\x00 a b c d e", 13 },   /* more than are kept */
    };

    for (size_t i = 0; i < sizeof(damaged) / sizeof(damaged[0]); i++) {
        write_record(REF_ORDERS_RECORD, damaged[i].bytes, damaged[i].len);
        (void)start();
        m.updates = true;
        TEST_ASSERT_EQUAL_INT(REF_ORDER_TOO_OFTEN, restart("r-9"));
        TEST_ASSERT_EQUAL_INT(REF_ORDER_TOO_OFTEN, update("u-9"));
        now_s = REF_RESTART_EVERY_S;
        TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart("r-9"));
        m.asked = false;
        TEST_ASSERT_EQUAL_STRING("", m.before[0]);
    }
}

/* A release before the limits kept only the last order: an update from it
 * forgets nothing, and neither does the way back. */
static void test_the_last_orders_record_is_as_it_was_before_the_limits(void)
{
    uint8_t record[64];
    size_t len = 0;

    write_record(REF_MAINT_RECORD, "\x01\x01u-42", 6);
    TEST_ASSERT_TRUE(start());
    TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, restart("u-42"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart("r-1"));
    done(true);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_store_read(&pal, REF_MAINT_RECORD, record, sizeof(record), &len));
    TEST_ASSERT_EQUAL_size_t(5, len);
    TEST_ASSERT_EQUAL_MEMORY("\x01\x01r-1", record, 5);
}

static void test_an_update_is_noted_only_by_a_device_that_takes_them(void)
{
    static const char json[] = "{\"op\":\"update\",\"id\":\"u-42\",\"version\":\"1.3.0\"}";

    TEST_ASSERT_EQUAL_INT(REF_ORDER_UNKNOWN, order(json));
    m.updates = true;
    TEST_ASSERT_EQUAL_INT(REF_ORDER_UPDATE, order(json));
    TEST_ASSERT_TRUE(m.update);
    TEST_ASSERT_FALSE(m.asked);
    TEST_ASSERT_EQUAL_STRING("u-42", m.update_id);
    TEST_ASSERT_EQUAL_STRING("1.3.0", m.version);
    TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, order(json));   /* one at a time */
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RETAINED, ref_maint_order(&m, (const uint8_t *)json, strlen(json), true, now_s));

    TEST_ASSERT_EQUAL_INT(IOTC_OK, ref_maint_taken(&m, &pal, now_s));
    TEST_ASSERT_FALSE(m.update);
    TEST_ASSERT_EQUAL_STRING("u-42", m.last);
    TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, order(json));
    TEST_ASSERT_FALSE(ref_maint_start(&m, &pal));   /* no restart of its own */
    TEST_ASSERT_EQUAL_STRING("u-42", m.last);
}

static void test_a_restart_is_taken_while_an_update_is_under_way(void)
{
    m.updates = true;
    TEST_ASSERT_EQUAL_INT(REF_ORDER_UPDATE, order("{\"op\":\"update\",\"id\":\"u-42\",\"version\":\"1.3.0\"}"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, order("{\"op\":\"restart\",\"id\":\"r-17\"}"));
    TEST_ASSERT_TRUE(m.asked);
    m.update = false;   /* and then no update more */
    TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, order("{\"op\":\"update\",\"id\":\"u-43\",\"version\":\"1.3.0\"}"));
}

/* Ordered while the update was under way, and done: the update's own restart
 * doesn't make the device forget it. */
static void test_a_restart_during_an_update_is_still_known_after_it(void)
{
    m.updates = true;
    TEST_ASSERT_EQUAL_INT(REF_ORDER_UPDATE, update("u-1"));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, ref_maint_taken(&m, &pal, now_s));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, restart("r-1"));
    done(true);
    TEST_ASSERT_TRUE(start());
    ref_maint_restart(&m, "u-1");
    done(true);
    TEST_ASSERT_TRUE(start());
    m.updates = true;
    TEST_ASSERT_EQUAL_STRING("u-1", m.last);
    TEST_ASSERT_EQUAL_UINT32(1, m.restarts.used);
    TEST_ASSERT_EQUAL_UINT32(1, m.updated.used);
    TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, restart("r-1"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_DONE, update("u-1"));
}

static void test_an_update_without_a_good_version_is_malformed(void)
{
    m.updates = true;
    TEST_ASSERT_EQUAL_INT(REF_ORDER_MALFORMED, order("{\"op\":\"update\",\"id\":\"u-42\"}"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_MALFORMED, order("{\"op\":\"update\",\"id\":\"u-42\",\"version\":3}"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_MALFORMED, order("{\"op\":\"update\",\"id\":\"u-42\",\"version\":\"a/b\"}"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_MALFORMED, order("{\"op\":\"update\",\"id\":\"u-42\",\"version\":\"1 2\"}"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_MALFORMED, order("{\"op\":\"update\",\"version\":\"1.3.0\"}"));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_UNKNOWN, order("{\"op\":\"updatE\",\"id\":\"u-42\",\"version\":\"1.3.0\"}"));
    TEST_ASSERT_FALSE(m.update);
}

static void test_the_names_in_the_log(void)
{
    TEST_ASSERT_EQUAL_STRING("restart", ref_order_name(REF_ORDER_RESTART));
    TEST_ASSERT_EQUAL_STRING("update", ref_order_name(REF_ORDER_UPDATE));
    TEST_ASSERT_EQUAL_STRING("done", ref_order_name(REF_ORDER_DONE));
    TEST_ASSERT_EQUAL_STRING("too_often", ref_order_name(REF_ORDER_TOO_OFTEN));
    TEST_ASSERT_EQUAL_STRING("retained", ref_order_name(REF_ORDER_RETAINED));
    TEST_ASSERT_EQUAL_STRING("unknown", ref_order_name(REF_ORDER_UNKNOWN));
    TEST_ASSERT_EQUAL_STRING("malformed", ref_order_name(REF_ORDER_MALFORMED));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_new_device_has_done_no_order);
    RUN_TEST(test_an_order_to_restart_is_noted);
    RUN_TEST(test_another_order_while_one_is_under_way_is_not_taken);
    RUN_TEST(test_the_last_order_is_not_done_again_after_the_restart);
    RUN_TEST(test_without_the_mark_the_start_says_nothing_and_writes_nothing);
    RUN_TEST(test_a_retained_order_is_never_done);
    RUN_TEST(test_what_is_not_an_order_does_nothing);
    RUN_TEST(test_the_longest_id_is_kept_whole);
    RUN_TEST(test_a_damaged_record_is_as_none);
    RUN_TEST(test_storage_that_fails_restarts_only_a_device_that_has_run_for_a_while);
    RUN_TEST(test_a_power_cut_while_the_order_is_stored);
    RUN_TEST(test_what_an_older_version_did_is_not_forgotten);
    RUN_TEST(test_without_the_last_order_the_ones_before_it_are_known);
    RUN_TEST(test_the_orders_before_the_last_are_known_too);
    RUN_TEST(test_restarts_are_limited_across_restarts_whatever_their_ids);
    RUN_TEST(test_restarts_and_updates_have_a_limit_each);
    RUN_TEST(test_an_update_that_is_not_taken_is_not_counted);
    RUN_TEST(test_an_updates_restart_is_always_done_and_not_counted);
    RUN_TEST(test_a_damaged_record_of_the_orders_counts_as_used_up);
    RUN_TEST(test_the_last_orders_record_is_as_it_was_before_the_limits);
    RUN_TEST(test_an_update_is_noted_only_by_a_device_that_takes_them);
    RUN_TEST(test_a_restart_is_taken_while_an_update_is_under_way);
    RUN_TEST(test_a_restart_during_an_update_is_still_known_after_it);
    RUN_TEST(test_an_update_without_a_good_version_is_malformed);
    RUN_TEST(test_the_names_in_the_log);
    return UNITY_END();
}
