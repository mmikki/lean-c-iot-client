/*
 * The reference applications' commands (app/ref_commands.h): ping with
 * its ID and uptime, the LED, a refusal of any other, and of what can't be read;
 * the longest reply fits; the uptime across the clock's wrap.
 */
#include <string.h>

#include "ref_commands.h"
#include "unity.h"

static char reply[REF_REPLY_MAX];
static size_t reply_len;

static const ref_io_t *io;   /* what the device has: NULL, nothing */
static bool led_works;
static int led_is;           /* -1: never set */

static bool led(void *ctx, bool on)
{
    (void)ctx;
    if (led_works) {
        led_is = on ? 1 : 0;
    }
    return led_works;
}

static const ref_io_t with_led = { NULL, NULL, NULL, led, NULL };

void setUp(void)
{
    memset(reply, 0, sizeof(reply));
    reply_len = 0;
    io = NULL;
    led_works = true;
    led_is = -1;
}

void tearDown(void)
{
}

static ref_cmd_t run(const char *cmd, uint32_t uptime_s)
{
    ref_cmd_t c = ref_command((const uint8_t *)cmd, strlen(cmd), uptime_s, io, reply, sizeof(reply), &reply_len);

    TEST_ASSERT_NOT_EQUAL_size_t(0, reply_len);
    reply[reply_len < sizeof(reply) ? reply_len : sizeof(reply) - 1U] = '\0';
    return c;
}

static void test_ping_is_answered_with_its_id_and_the_uptime(void)
{
    TEST_ASSERT_EQUAL_INT(REF_CMD_PING, run("{\"do\":\"ping\",\"id\":7}", 123));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"ping\",\"id\":7,\"uptime_s\":123}", reply);
    TEST_ASSERT_EQUAL_INT(REF_CMD_PING, run("{\"id\":\"a-1:b_2.c\",\"do\":\"ping\",\"more\":[1]}", 0));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"ping\",\"id\":\"a-1:b_2.c\",\"uptime_s\":0}", reply);
}

static void test_ping_without_an_id_is_answered_without_one(void)
{
    TEST_ASSERT_EQUAL_INT(REF_CMD_PING, run("{\"do\":\"ping\"}", 4294967295U));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"ping\",\"uptime_s\":4294967295}", reply);
}

static void test_a_command_it_does_not_know_is_refused(void)
{
    TEST_ASSERT_EQUAL_INT(REF_CMD_UNKNOWN, run("{\"do\":\"reboot\",\"id\":\"x\"}", 5));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"reboot\",\"id\":\"x\",\"error\":\"unknown\"}", reply);
    TEST_ASSERT_EQUAL_INT(REF_CMD_UNKNOWN, run("{\"do\":\"pin\"}", 5));
    TEST_ASSERT_EQUAL_INT(REF_CMD_UNKNOWN, run("{\"do\":\"pings\"}", 5));
}

static void test_the_led_is_set_and_then_answered(void)
{
    io = &with_led;
    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, run("{\"do\":\"led\",\"id\":8,\"on\":true}", 5));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"led\",\"id\":8,\"on\":true}", reply);
    TEST_ASSERT_EQUAL_INT(1, led_is);
    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, run("{\"do\":\"led\",\"on\":false}", 5));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"led\",\"on\":false}", reply);
    TEST_ASSERT_EQUAL_INT(0, led_is);
    led_works = false;
    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, run("{\"do\":\"led\",\"id\":9,\"on\":true}", 5));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"led\",\"id\":9,\"error\":\"failed\"}", reply);
}

static void test_a_malformed_led_command_does_nothing(void)
{
    static const char *const bad[] = {
        "{\"do\":\"led\"}",
        "{\"do\":\"led\",\"on\":1}",
        "{\"do\":\"led\",\"on\":\"true\"}",
        "{\"do\":\"led\",\"on\":null}",
        "{\"do\":\"led\",\"id\":\"has space\",\"on\":true}",
    };

    io = &with_led;
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(REF_CMD_MALFORMED, run(bad[i], 1), bad[i]);
        TEST_ASSERT_EQUAL_STRING_MESSAGE("{\"error\":\"malformed\"}", reply, bad[i]);
    }
    TEST_ASSERT_EQUAL_INT(-1, led_is);
}

static void test_a_device_without_an_led_does_not_know_the_command(void)
{
    static const ref_io_t none = { NULL, NULL, NULL, NULL, NULL };

    TEST_ASSERT_EQUAL_INT(REF_CMD_UNKNOWN, run("{\"do\":\"led\",\"on\":true}", 5));
    io = &none;
    TEST_ASSERT_EQUAL_INT(REF_CMD_UNKNOWN, run("{\"do\":\"led\",\"on\":true}", 5));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"led\",\"error\":\"unknown\"}", reply);
}

/* Nothing the device can't vouch for is repeated in its reply. */
static void test_what_it_cannot_read_is_refused_without_repeating_it(void)
{
    static const char *const bad[] = {
        "",
        "not json",
        "[\"ping\"]",
        "{}",
        "{\"do\":1}",
        "{\"do\":\"\"}",
        "{\"do\":\"p i n g\"}",
        "{\"do\":\"pi\\\"ng\"}",
        "{\"do\":\"ping\",\"id\":\"\"}",
        "{\"do\":\"ping\",\"id\":\"has space\"}",
        "{\"do\":\"ping\",\"id\":-1}",
        "{\"do\":\"ping\",\"id\":1.5}",
        "{\"do\":\"ping\",\"id\":4294967296}",
        "{\"do\":\"ping\",\"id\":true}",
        "{\"do\":\"ping\",\"id\":{}}",
        "{\"do\":\"ping\",\"id\":\"123456789012345678901234567890123\"}",
        "{\"do\":\"123456789012345678901234567890123\"}",
        "{\"do\":\"ping\"",
    };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(REF_CMD_MALFORMED, run(bad[i], 1), bad[i]);
        TEST_ASSERT_EQUAL_STRING_MESSAGE("{\"error\":\"malformed\"}", reply, bad[i]);
    }
}

static void test_the_longest_reply_fits(void)
{
    const char *cmd = "{\"do\":\"abcdefghijklmnopqrstuvwxyz012345\",\"id\":\"abcdefghijklmnopqrstuvwxyz012345\"}";

    TEST_ASSERT_EQUAL_INT(REF_CMD_UNKNOWN, run(cmd, 1));
    TEST_ASSERT_LESS_OR_EQUAL_size_t(REF_REPLY_MAX, reply_len);
    TEST_ASSERT_EQUAL_INT(REF_CMD_PING, run("{\"do\":\"ping\",\"id\":\"abcdefghijklmnopqrstuvwxyz012345\"}",
                                            4294967295U));
}

static void test_a_reply_that_does_not_fit_is_none(void)
{
    char small[8];
    size_t len = 99;

    (void)ref_command((const uint8_t *)"{\"do\":\"ping\"}", 13, 1, NULL, small, sizeof(small), &len);
    TEST_ASSERT_EQUAL_size_t(0, len);
}

static void test_the_names_in_the_log(void)
{
    TEST_ASSERT_EQUAL_STRING("ping", ref_command_name(REF_CMD_PING));
    TEST_ASSERT_EQUAL_STRING("led", ref_command_name(REF_CMD_LED));
    TEST_ASSERT_EQUAL_STRING("unknown", ref_command_name(REF_CMD_UNKNOWN));
    TEST_ASSERT_EQUAL_STRING("malformed", ref_command_name(REF_CMD_MALFORMED));
}

static void test_what_is_done_every_so_often_is_due_however_long_it_was_off(void)
{
    static const uint32_t days[] = { 0U, 1U, 24U, 25U, 30U, 49U, 60U };

    for (size_t i = 0; i < sizeof(days) / sizeof(days[0]); i++) {
        uint32_t now = 5000U;
        ref_timer_t t = { now, 0 };

        TEST_ASSERT_TRUE(ref_due(&t, now, 1000U, true));
        TEST_ASSERT_FALSE(ref_due(&t, now + 999U, 1000U, true));
        TEST_ASSERT_TRUE(ref_due(&t, now + 1000U, 1000U, true));
        now += 1000U;
        for (uint32_t d = 0; d < days[i]; d++) {
            now += 86400000U;
            TEST_ASSERT_FALSE(ref_due(&t, now, 1000U, false));
        }
        now += 1000U;
        TEST_ASSERT_TRUE_MESSAGE(ref_due(&t, now, 1000U, true), "on again");
        TEST_ASSERT_EQUAL_UINT32(now + 1000U, t.at);
    }
}

/* An hour, then 5 s: due 5 s after the last time, or at once if that has
 * passed, and once however often the interval changes. */
static void test_a_new_interval_counts_from_the_last_time(void)
{
    const uint32_t hour = 3600000U;
    uint32_t now = UINT32_MAX - 2000U;   /* and across the clock's wrap */
    ref_timer_t t = { now, 0 };

    TEST_ASSERT_TRUE(ref_due(&t, now, hour, true));
    ref_every(&t, 5000U);
    TEST_ASSERT_EQUAL_UINT32(now + 5000U, t.at);
    TEST_ASSERT_FALSE(ref_due(&t, now + 4999U, 5000U, true));
    TEST_ASSERT_TRUE(ref_due(&t, now + 5000U, 5000U, true));
    now += 5000U;
    TEST_ASSERT_FALSE(ref_due(&t, now + 100U, hour, true));   /* a longer one: later */
    TEST_ASSERT_EQUAL_UINT32(now + hour, t.at);
    now += 60000U;
    TEST_ASSERT_TRUE(ref_due(&t, now, 5000U, true));          /* 5 s have long passed */
    for (uint32_t i = 1; i <= 10U; i++) {
        TEST_ASSERT_FALSE(ref_due(&t, now + i, 5000U + i, true));
    }
    TEST_ASSERT_FALSE(ref_due(&t, now + 1000U, 0, false));    /* off, then on with another */
    TEST_ASSERT_FALSE(ref_due(&t, now + 1999U, 2000U, true));
    TEST_ASSERT_TRUE(ref_due(&t, now + 2000U, 2000U, true));
}

static void test_the_uptime_counts_on_across_the_clocks_wrap(void)
{
    ref_uptime_t u;

    ref_uptime_start(&u, 4294966000U);   /* 1,296 ms before the wrap */
    TEST_ASSERT_EQUAL_UINT32(0, ref_uptime_s(&u, 4294966999U));
    TEST_ASSERT_EQUAL_UINT32(1, ref_uptime_s(&u, 4294967295U));
    TEST_ASSERT_EQUAL_UINT32(3, ref_uptime_s(&u, 2000U));   /* 3,296 ms in all */
    TEST_ASSERT_EQUAL_UINT32(3, ref_uptime_s(&u, 2000U));
    TEST_ASSERT_EQUAL_UINT32(3, ref_uptime_s(&u, 2703U));   /* 3,999 */
    TEST_ASSERT_EQUAL_UINT32(4, ref_uptime_s(&u, 2704U));
}

static void test_an_older_time_is_no_jump_of_the_uptime(void)
{
    ref_uptime_t u;

    ref_uptime_start(&u, 1000);
    TEST_ASSERT_EQUAL_UINT32(5, ref_uptime_s(&u, 6000));
    TEST_ASSERT_EQUAL_UINT32(5, ref_uptime_s(&u, 5999));   /* read before that call */
    TEST_ASSERT_EQUAL_UINT32(5, ref_uptime_s(&u, 6999));
    TEST_ASSERT_EQUAL_UINT32(6, ref_uptime_s(&u, 7000));   /* and none was counted twice */
    TEST_ASSERT_EQUAL_UINT32(6U + 2147483U, ref_uptime_s(&u, 7000U + 2147483000U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ping_is_answered_with_its_id_and_the_uptime);
    RUN_TEST(test_ping_without_an_id_is_answered_without_one);
    RUN_TEST(test_a_command_it_does_not_know_is_refused);
    RUN_TEST(test_the_led_is_set_and_then_answered);
    RUN_TEST(test_a_malformed_led_command_does_nothing);
    RUN_TEST(test_a_device_without_an_led_does_not_know_the_command);
    RUN_TEST(test_what_it_cannot_read_is_refused_without_repeating_it);
    RUN_TEST(test_the_longest_reply_fits);
    RUN_TEST(test_a_reply_that_does_not_fit_is_none);
    RUN_TEST(test_the_names_in_the_log);
    RUN_TEST(test_what_is_done_every_so_often_is_due_however_long_it_was_off);
    RUN_TEST(test_a_new_interval_counts_from_the_last_time);
    RUN_TEST(test_the_uptime_counts_on_across_the_clocks_wrap);
    RUN_TEST(test_an_older_time_is_no_jump_of_the_uptime);
    return UNITY_END();
}
