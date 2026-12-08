/* The core's time comparisons, across the 32-bit wrap (architecture, 4.1). */
#include "iotc_time.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void test_a_deadline_is_reached_at_and_after_it(void)
{
    TEST_ASSERT_FALSE(iotc_time_reached(999U, 1000U));
    TEST_ASSERT_TRUE(iotc_time_reached(1000U, 1000U));
    TEST_ASSERT_TRUE(iotc_time_reached(1001U, 1000U));
}

static void test_comparisons_hold_across_the_wrap(void)
{
    uint32_t before_wrap = UINT32_MAX - 10U;
    uint32_t after_wrap = 20U;   /* 31 ms later */

    TEST_ASSERT_FALSE(iotc_time_reached(before_wrap, after_wrap));
    TEST_ASSERT_TRUE(iotc_time_reached(after_wrap, before_wrap));
    TEST_ASSERT_EQUAL_UINT32(before_wrap, iotc_time_earlier(before_wrap, after_wrap));
    TEST_ASSERT_EQUAL_UINT32(before_wrap, iotc_time_earlier(after_wrap, before_wrap));
    TEST_ASSERT_EQUAL_UINT32(31U, iotc_time_until(before_wrap, after_wrap));
}

static void test_time_until_a_passed_deadline_is_zero(void)
{
    TEST_ASSERT_EQUAL_UINT32(0U, iotc_time_until(5000U, 4000U));
    TEST_ASSERT_EQUAL_UINT32(0U, iotc_time_until(10U, UINT32_MAX));
    TEST_ASSERT_EQUAL_UINT32(1000U, iotc_time_until(4000U, 5000U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_deadline_is_reached_at_and_after_it);
    RUN_TEST(test_comparisons_hold_across_the_wrap);
    RUN_TEST(test_time_until_a_passed_deadline_is_zero);
    return UNITY_END();
}
