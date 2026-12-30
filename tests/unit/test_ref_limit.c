/*
 * The reference applications' limits (app/ref_limit.h, CMD-3): some at once,
 * then one more each so many seconds; time that isn't used isn't saved up; what was
 * used before a restart counts; and when a refusal is a problem no longer.
 */
#include "ref_limit.h"
#include "unity.h"

static const ref_limit_rule_t rule = { 3, 10 };
static ref_limit_t l;

void setUp(void)
{
    l = (ref_limit_t){ 0, 0 };
}

void tearDown(void)
{
}

/* How many of n are taken at that time. */
static unsigned take(unsigned n, uint32_t now_s)
{
    unsigned taken = 0;

    while (n-- != 0U) {
        taken += ref_limit_take(&l, &rule, now_s) ? 1U : 0U;
    }
    return taken;
}

static void test_some_at_once_and_then_one_each_interval(void)
{
    TEST_ASSERT_EQUAL_UINT(3, take(5, 100));
    TEST_ASSERT_EQUAL_UINT(0, take(1, 109));
    TEST_ASSERT_EQUAL_UINT(1, take(5, 110));
    TEST_ASSERT_EQUAL_UINT(0, take(5, 119));
    TEST_ASSERT_EQUAL_UINT(2, take(5, 135));   /* and 5 s of the next */
    TEST_ASSERT_EQUAL_UINT(0, take(5, 139));
    TEST_ASSERT_EQUAL_UINT(1, take(5, 140));
}

static void test_asking_uses_nothing(void)
{
    for (int i = 0; i < 10; i++) {
        TEST_ASSERT_TRUE(ref_limit_left(&l, &rule, 100));
    }
    TEST_ASSERT_EQUAL_UINT(3, take(5, 100));
    for (int i = 0; i < 10; i++) {
        TEST_ASSERT_FALSE(ref_limit_left(&l, &rule, 105));   /* nor does it start the wait again */
    }
    TEST_ASSERT_TRUE(ref_limit_left(&l, &rule, 110));
}

static void test_a_quiet_time_gives_back_no_more_than_was_used(void)
{
    TEST_ASSERT_EQUAL_UINT(3, take(5, 0));
    TEST_ASSERT_EQUAL_UINT(3, take(9, 4000000000U));
    TEST_ASSERT_EQUAL_UINT(0, take(9, 4000000009U));
}

static void test_what_was_used_before_a_restart_counts(void)
{
    l.used = 3;
    TEST_ASSERT_EQUAL_UINT(0, take(5, 9));
    TEST_ASSERT_EQUAL_UINT(1, take(5, 10));
}

static void test_a_refusal_is_a_problem_for_an_hour_and_logged_once_a_second(void)
{
    ref_refused_t r = { false, 0, 0, 0, 0 };

    TEST_ASSERT_FALSE(ref_refused_over(&r, 5000));
    TEST_ASSERT_FALSE(ref_refused_log(&r, 5000));
    for (int i = 0; i < 100; i++) {
        ref_refused_now(&r, 0);
        TEST_ASSERT_EQUAL(i == 0, ref_refused_log(&r, 0));   /* the first */
    }
    TEST_ASSERT_TRUE(ref_refused_log(&r, 1));    /* and then all of them */
    TEST_ASSERT_EQUAL_UINT32(100, r.logged);
    TEST_ASSERT_FALSE(ref_refused_log(&r, 2));   /* nothing new */
    ref_refused_now(&r, 100);
    TEST_ASSERT_TRUE(ref_refused_log(&r, 100));
    TEST_ASSERT_FALSE(ref_refused_over(&r, 100U + REF_REFUSED_S - 1U));
    TEST_ASSERT_TRUE(ref_refused_over(&r, 100U + REF_REFUSED_S));
    TEST_ASSERT_FALSE(ref_refused_over(&r, 100U + REF_REFUSED_S));   /* once */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_some_at_once_and_then_one_each_interval);
    RUN_TEST(test_asking_uses_nothing);
    RUN_TEST(test_a_quiet_time_gives_back_no_more_than_was_used);
    RUN_TEST(test_what_was_used_before_a_restart_counts);
    RUN_TEST(test_a_refusal_is_a_problem_for_an_hour_and_logged_once_a_second);
    return UNITY_END();
}
