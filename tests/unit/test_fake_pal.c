/* The fake PAL behaves as the PAL contract says, so tests built on it mean
 * something (pal/include/iotc_pal.h). */
#include <string.h>

#include "fake_pal.h"
#include "unity.h"

static iotc_pal_t pal;

void setUp(void) { fake_pal_init(&pal); }
void tearDown(void) {}

static void test_resolving_and_connecting_are_pending_until_the_test_says(void)
{
    iotc_addr_t a;
    TEST_ASSERT_EQUAL_INT(0, pal_resolve_start(&pal, "broker.test"));
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_PENDING, pal_resolve_poll(&pal, &a));
    pal.resolve_result = 0;
    pal.resolved.family = 4;
    TEST_ASSERT_EQUAL_INT(0, pal_resolve_poll(&pal, &a));
    TEST_ASSERT_EQUAL_UINT8(4, a.family);

    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR, pal_sock_connect_poll(&pal));   /* not started */
    TEST_ASSERT_EQUAL_INT(0, pal_sock_connect(&pal, &a, 8883));
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_PENDING, pal_sock_connect_poll(&pal));
    pal.connect_result = 0;
    TEST_ASSERT_EQUAL_INT(0, pal_sock_connect_poll(&pal));
}

static void test_the_socket_never_blocks(void)
{
    uint8_t buf[8];
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_WOULD_BLOCK, pal_sock_recv(&pal, buf, sizeof(buf)));
    fake_pal_server_sends(&pal, "hello", 5);
    TEST_ASSERT_EQUAL_INT(5, pal_sock_recv(&pal, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_MEMORY("hello", buf, 5);
    pal.rx_closed = true;
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_CLOSED, pal_sock_recv(&pal, buf, sizeof(buf)));

    pal.send_room = 3;
    TEST_ASSERT_EQUAL_INT(3, pal_sock_send(&pal, (const uint8_t *)"abcdef", 6));
    TEST_ASSERT_EQUAL_MEMORY("abc", pal.tx, 3);
    pal_sock_close(&pal);
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR, pal_sock_send(&pal, (const uint8_t *)"x", 1));
}

static void test_the_clock_and_wall_time_are_the_tests(void)
{
    int64_t t;
    pal.now_ms = 1234;
    TEST_ASSERT_EQUAL_UINT32(1234U, pal_now_ms(&pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, pal_wall_time(&pal, &t));
    pal.wall_time_known = true;
    pal.wall_time = 1765188000;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_wall_time(&pal, &t));
    TEST_ASSERT_TRUE(t == 1765188000);
}

static void test_wakes_waits_and_logs_are_recorded(void)
{
    pal_wake(&pal);
    pal_wait(&pal, 500U, IOTC_WAIT_READ);
    TEST_ASSERT_EQUAL_UINT(1, pal.wakes);
    TEST_ASSERT_EQUAL_UINT32(500U, pal.waited_until);

    iotc_log_event_t e = { IOTC_LOG_INFO, "core", "conn.state", NULL, 0 };
    pal_log(&pal, &e);
    TEST_ASSERT_EQUAL_INT(0, fake_pal_find_log(&pal, "conn.state"));
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log(&pal, "conn.lost"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_resolving_and_connecting_are_pending_until_the_test_says);
    RUN_TEST(test_the_socket_never_blocks);
    RUN_TEST(test_the_clock_and_wall_time_are_the_tests);
    RUN_TEST(test_wakes_waits_and_logs_are_recorded);
    return UNITY_END();
}
