/*
 * The reference applications' maintenance orders (app/ref_maint.h): which
 * order restarts the device and which doesn't, the last one done across a
 * restart, damaged storage, and storage that fails.
 */
#include <string.h>

#include "fake_pal.h"
#include "ref_maint.h"
#include "unity.h"

static iotc_pal_t pal;
static ref_maint_t m;

void setUp(void)
{
    fake_pal_init(&pal);
    TEST_ASSERT_FALSE(ref_maint_start(&m, &pal));
}

void tearDown(void)
{
}

static ref_order_t order(const char *json)
{
    return ref_maint_order(&m, (const uint8_t *)json, strlen(json), false);
}

static void write_record(const void *data, size_t len)
{
    const iotc_blob_t part = { data, len };

    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_store_write(&pal, REF_MAINT_RECORD, &part, 1));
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
    TEST_ASSERT_EQUAL_INT(IOTC_OK, ref_maint_done(&m, &pal, true));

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
    TEST_ASSERT_EQUAL_INT(IOTC_OK, ref_maint_done(&m, &pal, false));
    TEST_ASSERT_FALSE(ref_maint_start(&m, &pal));
    TEST_ASSERT_EQUAL_STRING("r-17", m.last);
    TEST_ASSERT_EQUAL_UINT(1, pal.store.writes);
}

static void test_a_retained_order_is_never_done(void)
{
    static const char json[] = "{\"op\":\"restart\",\"id\":\"r-17\"}";

    TEST_ASSERT_EQUAL_INT(REF_ORDER_RETAINED, ref_maint_order(&m, (const uint8_t *)json, strlen(json), true));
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
    TEST_ASSERT_EQUAL_INT(IOTC_OK, ref_maint_done(&m, &pal, true));
    TEST_ASSERT_TRUE(ref_maint_start(&m, &pal));
    TEST_ASSERT_EQUAL_STRING("01234567890123456789012345678901", m.last);
}

static void test_a_damaged_record_is_as_none(void)
{
    static const char *const damaged[] = { "\x01", "\x01\x01", "\x02\x01r-17", "\x01\x01r 17",
                                           "\001\001012345678901234567890123456789012" };

    for (size_t i = 0; i < sizeof(damaged) / sizeof(damaged[0]); i++) {
        write_record(damaged[i], strlen(damaged[i]));
        TEST_ASSERT_FALSE(ref_maint_start(&m, &pal));
        TEST_ASSERT_EQUAL_STRING("", m.last);
        TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, order("{\"op\":\"restart\",\"id\":\"r-17\"}"));
    }
}

static void test_storage_that_fails_is_told_and_keeps_the_order_before(void)
{
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, order("{\"op\":\"restart\",\"id\":\"r-17\"}"));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, ref_maint_done(&m, &pal, true));
    pal.store.write_fails = IOTC_E_FULL;
    TEST_ASSERT_TRUE(ref_maint_start(&m, &pal));   /* the mark can't be cleared */
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, order("{\"op\":\"restart\",\"id\":\"r-18\"}"));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FULL, ref_maint_done(&m, &pal, true));
    (void)ref_maint_start(&m, &pal);
    TEST_ASSERT_EQUAL_STRING("r-17", m.last);

    pal.store.none = true;
    TEST_ASSERT_FALSE(ref_maint_start(&m, &pal));
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RESTART, order("{\"op\":\"restart\",\"id\":\"r-19\"}"));
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, ref_maint_done(&m, &pal, true));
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
    TEST_ASSERT_EQUAL_INT(REF_ORDER_RETAINED, ref_maint_order(&m, (const uint8_t *)json, strlen(json), true));

    TEST_ASSERT_EQUAL_INT(IOTC_OK, ref_maint_taken(&m, &pal));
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
    RUN_TEST(test_storage_that_fails_is_told_and_keeps_the_order_before);
    RUN_TEST(test_an_update_is_noted_only_by_a_device_that_takes_them);
    RUN_TEST(test_a_restart_is_taken_while_an_update_is_under_way);
    RUN_TEST(test_an_update_without_a_good_version_is_malformed);
    RUN_TEST(test_the_names_in_the_log);
    return UNITY_END();
}
