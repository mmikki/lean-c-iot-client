/* The JSON writer (REG-11): exact output, escaping, and never a byte past
 * its buffer. */
#include <string.h>

#include "iotc/iotc_json.h"
#include "unity.h"

static char buf[256];
static iotc_json_writer_t w;
static size_t len;

void setUp(void) { memset(buf, 0x5A, sizeof(buf)); }
void tearDown(void) {}

static void assert_written(const char *expected)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_finish(&w, &len));
    TEST_ASSERT_EQUAL_size_t(strlen(expected), len);
    TEST_ASSERT_EQUAL_MEMORY(expected, buf, len);
}

static void test_an_empty_message_is_an_empty_object(void)
{
    iotc_json_begin(&w, buf, sizeof(buf));
    assert_written("{}");
}

static void test_members_and_objects_get_their_commas(void)
{
    iotc_json_begin(&w, buf, sizeof(buf));
    iotc_json_u32(&w, "v", 1);
    iotc_json_obj(&w, "a");
    iotc_json_obj(&w, "empty");
    iotc_json_end(&w);
    iotc_json_bool(&w, "t", true);
    iotc_json_bool(&w, "f", false);
    iotc_json_end(&w);
    iotc_json_strn(&w, "s", "abc", 2);
    assert_written("{\"v\":1,\"a\":{\"empty\":{},\"t\":true,\"f\":false},\"s\":\"ab\"}");
}

static void test_numbers_cover_the_whole_u32_range(void)
{
    iotc_json_begin(&w, buf, sizeof(buf));
    iotc_json_u32(&w, "zero", 0);
    iotc_json_u32(&w, "max", UINT32_MAX);
    assert_written("{\"zero\":0,\"max\":4294967295}");
}

static void test_strings_and_keys_are_escaped(void)
{
    iotc_json_begin(&w, buf, sizeof(buf));
    iotc_json_str(&w, "q\"k", "a\"b\\c\nd\re\tf\x01g\x1fh");
    iotc_json_str(&w, "utf8", "\xc3\xa4");   /* passes through */
    assert_written("{\"q\\\"k\":\"a\\\"b\\\\c\\nd\\re\\tf\\u0001g\\u001fh\",\"utf8\":\"\xc3\xa4\"}");
}

static void test_no_size_writes_past_the_buffer_or_a_partial_message(void)
{
    /* Every capacity from 0 to the full size: the result is either the
     * whole message, or IOTC_E_TOO_LARGE, and nothing past cap changes. */
    static const char full[] = "{\"serial\":\"SX\\\"1\",\"client\":{\"max_packet\":1024,\"tls\":\"1.3\"}}";
    for (size_t cap = 0; cap <= sizeof(full) + 1U; cap++) {
        memset(buf, 0x5A, sizeof(buf));
        iotc_json_begin(&w, buf, cap);
        iotc_json_str(&w, "serial", "SX\"1");
        iotc_json_obj(&w, "client");
        iotc_json_u32(&w, "max_packet", 1024);
        iotc_json_str(&w, "tls", "1.3");
        iotc_json_end(&w);
        iotc_status_t s = iotc_json_finish(&w, &len);
        if (cap >= sizeof(full) - 1U) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_OK, s, "fits");
            TEST_ASSERT_EQUAL_MEMORY(full, buf, sizeof(full) - 1U);
        } else {
            TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_E_TOO_LARGE, s, "doesn't fit");
        }
        for (size_t i = cap; i < sizeof(buf); i++) {
            TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x5A, (uint8_t)buf[i], "written past cap");
        }
    }
}

static void test_unbalanced_objects_are_the_callers_bug(void)
{
    iotc_json_begin(&w, buf, sizeof(buf));
    iotc_json_obj(&w, "open");
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_json_finish(&w, &len));

    iotc_json_begin(&w, buf, sizeof(buf));
    iotc_json_end(&w);   /* closes the top level: not allowed */
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_json_finish(&w, &len));
}

static void test_nesting_stops_at_the_configured_depth(void)
{
    iotc_json_begin(&w, buf, sizeof(buf));
    for (int i = 0; i < IOTC_JSON_DEPTH_MAX; i++) {
        iotc_json_obj(&w, "d");
    }
    TEST_ASSERT_TRUE(w.failed);
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_json_finish(&w, &len));
}

static void test_signed_numbers_cover_their_whole_range(void)
{
    iotc_json_begin(&w, buf, sizeof(buf));
    iotc_json_i32(&w, "min", INT32_MIN);
    iotc_json_i32(&w, "dbm", -84);
    iotc_json_i32(&w, "zero", 0);
    iotc_json_i32(&w, "max", INT32_MAX);
    assert_written("{\"min\":-2147483648,\"dbm\":-84,\"zero\":0,\"max\":2147483647}");
}

static void test_arrays_hold_items_without_keys(void)
{
    iotc_json_begin(&w, buf, sizeof(buf));
    iotc_json_arr(&w, "empty");
    TEST_ASSERT_TRUE(iotc_json_empty(&w));
    iotc_json_end(&w);
    iotc_json_arr(&w, "problems");
    iotc_json_obj(&w, NULL);
    iotc_json_str(&w, "code", "fan");
    iotc_json_end(&w);
    TEST_ASSERT_FALSE(iotc_json_empty(&w));
    iotc_json_obj(&w, NULL);
    iotc_json_end(&w);
    iotc_json_u32(&w, NULL, 7);
    iotc_json_str(&w, NULL, "x");
    iotc_json_arr(&w, NULL);
    iotc_json_bool(&w, NULL, true);
    iotc_json_end(&w);
    iotc_json_end(&w);
    iotc_json_obj(&w, "after");   /* as deep as the array was, and an object again */
    iotc_json_u32(&w, "n", 1);
    iotc_json_end(&w);
    assert_written("{\"empty\":[],\"problems\":[{\"code\":\"fan\"},{},7,\"x\",[true]],\"after\":{\"n\":1}}");
}

static void test_a_key_too_many_or_too_few_is_the_callers_bug(void)
{
    iotc_json_begin(&w, buf, sizeof(buf));
    iotc_json_u32(&w, NULL, 1);
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_json_finish(&w, &len));

    iotc_json_begin(&w, buf, sizeof(buf));
    iotc_json_arr(&w, "a");
    iotc_json_u32(&w, "k", 1);
    iotc_json_end(&w);
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_json_finish(&w, &len));
}

static void test_a_copy_of_the_writer_takes_back_an_empty_object(void)
{
    iotc_json_writer_t before;

    iotc_json_begin(&w, buf, sizeof(buf));
    TEST_ASSERT_TRUE(iotc_json_empty(&w));
    iotc_json_u32(&w, "v", 1);
    TEST_ASSERT_FALSE(iotc_json_empty(&w));
    before = w;
    iotc_json_obj(&w, "platform");
    TEST_ASSERT_TRUE(iotc_json_empty(&w));   /* the object just opened */
    w = before;
    iotc_json_obj(&w, "app");
    iotc_json_str(&w, "version", "1");
    TEST_ASSERT_FALSE(iotc_json_empty(&w));
    iotc_json_end(&w);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_status(&w));
    assert_written("{\"v\":1,\"app\":{\"version\":\"1\"}}");
}

static void test_the_status_tells_at_once_that_something_didnt_fit(void)
{
    iotc_json_begin(&w, buf, 8);
    iotc_json_u32(&w, "v", 1);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_status(&w));
    iotc_json_str(&w, "long", "value");
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_json_status(&w));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_an_empty_message_is_an_empty_object);
    RUN_TEST(test_members_and_objects_get_their_commas);
    RUN_TEST(test_numbers_cover_the_whole_u32_range);
    RUN_TEST(test_strings_and_keys_are_escaped);
    RUN_TEST(test_no_size_writes_past_the_buffer_or_a_partial_message);
    RUN_TEST(test_unbalanced_objects_are_the_callers_bug);
    RUN_TEST(test_nesting_stops_at_the_configured_depth);
    RUN_TEST(test_signed_numbers_cover_their_whole_range);
    RUN_TEST(test_arrays_hold_items_without_keys);
    RUN_TEST(test_a_key_too_many_or_too_few_is_the_callers_bug);
    RUN_TEST(test_a_copy_of_the_writer_takes_back_an_empty_object);
    RUN_TEST(test_the_status_tells_at_once_that_something_didnt_fit);
    return UNITY_END();
}
