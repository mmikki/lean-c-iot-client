/* The health report's calls from other tasks (HLT-4; api-design.md, 48.3),
 * on real threads while reports go: a count lost or a problem mixed up,
 * for want of pal_lock(), fails the test. The client is played
 * (played_client.h). */
#include <pthread.h>
#include <string.h>

#include "iotc/iotc_health.h"
#include "iotc/iotc_health_modem.h"
#include "played_client.h"
#include "unity.h"

#define THREADS 4
#define CALLS 20000U

static iotc_health_modem_t modem;

/* --- The test ---------------------------------------------------------------------- */

void setUp(void) {}
void tearDown(void) {}

static void *task(void *arg)
{
    const char *code = arg;

    for (uint32_t i = 0; i < CALLS; i++) {
        iotc_health_work(&health, 2, 1);
        (void)iotc_health_problem(&health, code, (i & 1U) == 0U);
        (void)iotc_health_problem(&health, "shared", true);
    }
    return NULL;
}

/* The modem's driver, a task of its own: 5,000 losses of the registration,
 * and as many of the data connection. */
static void *driver(void *arg)
{
    iotc_health_modem_state_t now;

    (void)arg;
    memset(&now, 0, sizeof(now));
    for (uint32_t i = 0; i < CALLS; i++) {
        now.registered = (i & 3U) != 1U;
        now.data = (i & 3U) != 3U;
        now.cell = 1U + (i & 1U);
        now.cause = now.data ? 0 : 36;
        iotc_health_modem_state(&modem, &now);
        iotc_health_modem_refused(&modem, IOTC_HEALTH_LAYER_NETWORK, 15);
        iotc_health_modem_data(&modem, i * 1000U, i * 500U);
        iotc_health_modem_signal(&modem, NULL);
    }
    return NULL;
}

static void test_other_tasks_may_call_while_reports_go(void)
{
    static char codes[THREADS][3] = { "p1", "p2", "p3", "p4" };
    pthread_t t[THREADS];
    pthread_t modems;

    played_start();
    played_answers = true;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_health_modem_init(&modem, &health));
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&modems, NULL, driver, NULL));
    for (size_t i = 0; i < THREADS; i++) {
        TEST_ASSERT_EQUAL_INT(0, pthread_create(&t[i], NULL, task, codes[i]));
    }
    for (unsigned int i = 0; i < 2000U; i++) {
        played_run_s(300);              /* so that each change may go */
    }
    for (size_t i = 0; i < THREADS; i++) {
        TEST_ASSERT_EQUAL_INT(0, pthread_join(t[i], NULL));
    }
    TEST_ASSERT_EQUAL_INT(0, pthread_join(modems, NULL));
    for (unsigned int i = 0; i < 40U; i++) {   /* two regular reports: the last ends, then none */
        played_run_s(300);
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(last_report, "\"app\":{\"expected\":160000,\"done\":80000}"), last_report);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(last_report, "\"problems\":[{\"code\":\"shared\","), last_report);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(last_report, "\"count\":80000}]"), last_report);   /* the others have ended */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(last_report, "\"registrations_lost\":5000,\"pdp_drops\":5000,\"pdp_failures\":0,"
                                                     "\"cell_changes\":19999,\"modem_resets\":0,\"tx_kb\":19999,\"rx_kb\":9999"), last_report);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(last_report, "\"rejects\":{\"15\":20000},\"pdp_causes\":{\"36\":5000}"), last_report);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_other_tasks_may_call_while_reports_go);
    return UNITY_END();
}
