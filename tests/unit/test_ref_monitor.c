/*
 * The reference applications' system monitor (app/ref_monitor.h): the check
 * and its answers, the record, and a simulated year of silence.
 */
#include <string.h>

#include "ref_monitor.h"
#include "unity.h"

#define HOUR 3600U
#define DAY 86400U
#define EVERY (DAY / 2U)

static ref_check_state_t c;
static const ref_monitor_conf_t conf = REF_MONITOR_DEFAULTS;

void setUp(void)
{
    ref_check_start(&c, EVERY, 0);
}

void tearDown(void)
{
}

static bool answer(const char *json)
{
    return ref_check_answer(&c, (const uint8_t *)json, strlen(json), false);
}

static ref_check_t look(uint32_t now_s)
{
    return ref_check_look(&c, now_s, true, true, 0x5f3a90c1U);
}

static void test_it_asks_twice_a_day_and_again_each_hour(void)
{
    char m[REF_CHECK_MAX];

    TEST_ASSERT_EQUAL_INT(REF_CHECK_NOTHING, look(EVERY - 1U));
    TEST_ASSERT_EQUAL_INT(REF_CHECK_ASK, look(EVERY));
    TEST_ASSERT_EQUAL_UINT(strlen("{\"id\":\"5f3a90c1\"}"), ref_check_message(&c, m, sizeof(m)));
    TEST_ASSERT_EQUAL_STRING("{\"id\":\"5f3a90c1\"}", m);
    TEST_ASSERT_EQUAL_UINT(0, ref_check_message(&c, m, 8));
    TEST_ASSERT_EQUAL_INT(REF_CHECK_NOTHING, look(EVERY + HOUR));
    TEST_ASSERT_EQUAL_INT(REF_CHECK_ASK, look(EVERY + HOUR + 1U));
    ref_check_heard(&c, EVERY + HOUR + 2U, 0);
    TEST_ASSERT_EQUAL_INT(REF_CHECK_NOTHING, look(2U * EVERY + HOUR + 1U));
    TEST_ASSERT_EQUAL_INT(REF_CHECK_ASK, look(2U * EVERY + HOUR + 2U));
}

static void test_a_fleets_checks_spread_out(void)
{
    for (uint32_t r = 0; r < 100U; r++) {
        ref_check_heard(&c, 0, r * 7919U * 7919U);
        TEST_ASSERT_TRUE(c.ask_s <= EVERY && c.ask_s >= EVERY - EVERY / 4U);
    }
    ref_check_heard(&c, 0, EVERY / 4U);
    TEST_ASSERT_EQUAL_UINT32(EVERY - EVERY / 4U, c.ask_s);
}

static void test_it_asks_only_when_registered_and_connects_again_after_a_day(void)
{
    /* Held: no check may be published, but a new connection brings an answer. */
    TEST_ASSERT_EQUAL_INT(REF_CHECK_NOTHING, ref_check_look(&c, DAY - 1U, true, false, 1));
    TEST_ASSERT_EQUAL_INT(REF_CHECK_NOTHING, ref_check_look(&c, DAY, false, false, 1));   /* connecting already */
    TEST_ASSERT_EQUAL_INT(REF_CHECK_RECONNECT, ref_check_look(&c, DAY + 5U, true, false, 1));
    TEST_ASSERT_EQUAL_INT(REF_CHECK_NOTHING, ref_check_look(&c, DAY + 6U, true, false, 1));   /* once */
    TEST_ASSERT_EQUAL_INT(REF_CHECK_RECONNECT, ref_check_look(&c, 2U * DAY + 5U, true, false, 1));   /* a day */
}

static void test_off_it_does_nothing(void)
{
    ref_check_start(&c, 0, 0);
    TEST_ASSERT_EQUAL_INT(REF_CHECK_NOTHING, look(0));
    TEST_ASSERT_EQUAL_INT(REF_CHECK_NOTHING, look(400U * DAY));
}

static void test_the_clocks_end_is_no_loop(void)
{
    ref_check_heard(&c, UINT32_MAX - 5U, 0);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, c.ask_s);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, c.reconnect_s);
}

static void test_only_the_answer_to_the_last_question_counts(void)
{
    static const char right[] = "{\"id\":\"5f3a90c1\"}";

    TEST_ASSERT_FALSE(answer("{\"id\":\"\"}"));   /* nothing asked */
    TEST_ASSERT_FALSE(answer(right));
    TEST_ASSERT_EQUAL_INT(REF_CHECK_ASK, look(EVERY));
    TEST_ASSERT_FALSE(answer("{\"id\":\"5f3a90c2\"}"));
    TEST_ASSERT_FALSE(answer("{\"id\":\"5f3a90c\"}"));
    TEST_ASSERT_FALSE(answer("{\"id\":\"5f3a90c11\"}"));
    TEST_ASSERT_FALSE(answer("{\"id\":1597673665}"));
    TEST_ASSERT_FALSE(answer("{}"));
    TEST_ASSERT_FALSE(answer("5f3a90c1"));
    TEST_ASSERT_FALSE(answer(""));
    TEST_ASSERT_FALSE(ref_check_answer(&c, (const uint8_t *)right, strlen(right), true));   /* retained */
    TEST_ASSERT_TRUE(answer("{\"do\":\"restart\",\"id\":\"5f3a90c1\"}"));   /* the rest means nothing */
    TEST_ASSERT_FALSE(answer(right));   /* a second time */
    TEST_ASSERT_EQUAL_INT(REF_CHECK_ASK, ref_check_look(&c, 2U * EVERY - 1U, true, true, 7));
    TEST_ASSERT_FALSE(answer(right));   /* late: another is asked by now */
    TEST_ASSERT_TRUE(answer("{\"id\":\"00000007\"}"));
}

static void test_a_refusal_of_this_device_is_an_answer_and_a_busy_server_is_none(void)
{
    static const uint8_t decided[] = { 0x85, 0x86, 0x87, 0x8A, 0x8C };
    unsigned int n = 0;

    for (unsigned int code = 0; code < 256U; code++) {
        n += ref_check_refusal((uint8_t)code) ? 1U : 0U;
    }
    TEST_ASSERT_EQUAL_UINT(sizeof(decided), n);
    for (size_t i = 0; i < sizeof(decided); i++) {
        TEST_ASSERT_TRUE(ref_check_refusal(decided[i]));
    }
}

static void test_the_record_is_read_as_written_and_nothing_else(void)
{
    static const char *const bad[] = { "",      "1",       "1 2",     "1 2\n\n",        " 1 2\n",       "1  2\n",
                                       "-1 2\n", "1 2 3\n", "x 2\n", "4294967296 2\n", "1 99999999999999999999999\n" };
    ref_monitor_rec_t r = { 4294967295U, 4294967295U }, got;
    char text[REF_MONITOR_TEXT_MAX];
    const size_t n = ref_monitor_write(&r, text, sizeof(text));

    TEST_ASSERT_EQUAL_STRING("4294967295 4294967295\n", text);
    TEST_ASSERT_TRUE(ref_monitor_read(&got, text, n));
    TEST_ASSERT_EQUAL_UINT32(r.restarts, got.restarts);
    TEST_ASSERT_EQUAL_UINT32(r.silent_s, got.silent_s);
    TEST_ASSERT_EQUAL_UINT(0, ref_monitor_write(&r, text, n));
    ref_monitor_count(&r, 1);   /* stays */
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, r.restarts);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, r.silent_s);
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_FALSE_MESSAGE(ref_monitor_read(&got, bad[i], strlen(bad[i])), bad[i]);
        TEST_ASSERT_EQUAL_UINT32(0, got.restarts);
    }
}

static void test_the_settings_are_in_order(void)
{
    ref_monitor_conf_t s = conf;

    TEST_ASSERT_TRUE(ref_monitor_conf_ok(&s));
    s.service_s = 0;
    TEST_ASSERT_FALSE(ref_monitor_conf_ok(&s));
    s.service_s = s.restart_s;
    TEST_ASSERT_FALSE(ref_monitor_conf_ok(&s));
    s = conf;
    s.longest_s = s.restart_s - 1U;
    TEST_ASSERT_FALSE(ref_monitor_conf_ok(&s));
}

/* A year in which no answer comes, looked at every 10 minutes. */
typedef struct {
    uint32_t restarts, first_month, service;
    uint32_t at[8];   /* the first ones, in hours */
} year_t;

static year_t year(bool stored, uint32_t random)
{
    ref_monitor_rec_t rec = { 0, 0 };
    year_t y;
    uint32_t start = 0;
    bool done = false;

    memset(&y, 0, sizeof(y));
    for (uint32_t t = 0; t < 365U * DAY; t += 600U) {
        const ref_monitor_now_t now = { stored ? &rec : NULL, t - start, random, false, false };

        switch (ref_monitor_step(&conf, &now)) {
        case REF_MONITOR_RESTART:
            if (y.restarts < 8U) {
                y.at[y.restarts] = t / HOUR;
            }
            y.restarts++;
            y.first_month += t < 30U * DAY ? 1U : 0U;
            ref_monitor_count(&rec, t - start);
            start = t;
            done = false;
            break;
        case REF_MONITOR_SERVICE:
            y.service += done ? 0U : 1U;
            done = true;
            break;
        case REF_MONITOR_NOTHING:
            TEST_ASSERT_TRUE(t - start < 2U * DAY);
            break;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(y.restarts, rec.restarts);
    TEST_ASSERT_EQUAL_UINT32(start, rec.silent_s);
    return y;
}

static void test_a_year_of_silence_has_few_restarts(void)
{
    static const uint32_t days[] = { 3, 9, 21, 35, 49 };
    const year_t y = year(true, 0);
    const year_t late = year(true, conf.spread_s - 1U);

    for (size_t i = 0; i < sizeof(days) / sizeof(days[0]); i++) {
        TEST_ASSERT_EQUAL_UINT32(days[i] * 24U, y.at[i]);
    }
    TEST_ASSERT_EQUAL_UINT32(27, y.restarts);
    TEST_ASSERT_EQUAL_UINT32(3, y.first_month);
    TEST_ASSERT_EQUAL_UINT32(28, y.service);   /* once before each, and one more */
    TEST_ASSERT_EQUAL_UINT32(3U * 24U + 6U, late.at[0]);
    TEST_ASSERT_TRUE(late.restarts <= 27U && late.restarts >= 26U);
}

static void test_without_a_record_it_always_waits_the_longest(void)
{
    const year_t y = year(false, 0);

    TEST_ASSERT_EQUAL_UINT32(14U * 24U, y.at[0]);
    TEST_ASSERT_EQUAL_UINT32(26, y.restarts);
}

static ref_monitor_step_t step(uint32_t silent_s, bool updating, bool put_off)
{
    static const ref_monitor_rec_t none = { 0, 0 };
    const ref_monitor_now_t now = { &none, silent_s, 0, updating, put_off };

    return ref_monitor_step(&conf, &now);
}

static void test_an_update_and_the_product_put_it_off_for_a_time(void)
{
    ref_monitor_conf_t no_spread = conf;
    const ref_monitor_rec_t none = { 0, 0 };
    const ref_monitor_now_t now = { &none, 3U * DAY, 12345, false, false };

    TEST_ASSERT_EQUAL_INT(REF_MONITOR_SERVICE, step(3U * DAY - 1U, false, false));
    TEST_ASSERT_EQUAL_INT(REF_MONITOR_RESTART, step(3U * DAY, false, false));
    TEST_ASSERT_EQUAL_INT(REF_MONITOR_NOTHING, step(3U * DAY, true, false));
    TEST_ASSERT_EQUAL_INT(REF_MONITOR_NOTHING, step(14U * DAY - 1U, true, false));
    TEST_ASSERT_EQUAL_INT(REF_MONITOR_RESTART, step(14U * DAY, true, false));   /* that is no update any more */
    TEST_ASSERT_EQUAL_INT(REF_MONITOR_SERVICE, step(4U * DAY - 1U, false, true));
    TEST_ASSERT_EQUAL_INT(REF_MONITOR_RESTART, step(4U * DAY, false, true));
    no_spread.spread_s = 0;
    TEST_ASSERT_EQUAL_INT(REF_MONITOR_RESTART, ref_monitor_step(&no_spread, &now));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_it_asks_twice_a_day_and_again_each_hour);
    RUN_TEST(test_a_fleets_checks_spread_out);
    RUN_TEST(test_it_asks_only_when_registered_and_connects_again_after_a_day);
    RUN_TEST(test_off_it_does_nothing);
    RUN_TEST(test_the_clocks_end_is_no_loop);
    RUN_TEST(test_only_the_answer_to_the_last_question_counts);
    RUN_TEST(test_a_refusal_of_this_device_is_an_answer_and_a_busy_server_is_none);
    RUN_TEST(test_the_record_is_read_as_written_and_nothing_else);
    RUN_TEST(test_the_settings_are_in_order);
    RUN_TEST(test_a_year_of_silence_has_few_restarts);
    RUN_TEST(test_without_a_record_it_always_waits_the_longest);
    RUN_TEST(test_an_update_and_the_product_put_it_off_for_a_time);
    return UNITY_END();
}
