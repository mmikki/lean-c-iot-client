/* Status names (API-3): every code has its own name. */
#include <string.h>

#include "iotc/iotc_types.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void test_every_status_has_its_own_name(void)
{
    const char *seen[IOTC_E_INTERNAL + 1];
    for (int s = IOTC_OK; s <= IOTC_E_INTERNAL; s++) {
        seen[s] = iotc_status_name((iotc_status_t)s);
        TEST_ASSERT_EQUAL_STRING_LEN("IOTC_", seen[s], 5);
        TEST_ASSERT_NOT_EQUAL(0, strcmp(seen[s], "IOTC_E_?"));
        for (int t = IOTC_OK; t < s; t++) {
            TEST_ASSERT_NOT_EQUAL(0, strcmp(seen[s], seen[t]));
        }
    }
    TEST_ASSERT_EQUAL_STRING("IOTC_E_GATED", iotc_status_name(IOTC_E_GATED));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_every_status_has_its_own_name);
    return UNITY_END();
}
