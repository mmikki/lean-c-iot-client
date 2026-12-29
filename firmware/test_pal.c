/*
 * The FreeRTOS PAL (pal/freertos) in QEMU, as test_pal_linux.c tests the
 * Linux PAL over loopback: here over QEMU's user network to the host,
 * 10.0.2.2, where tests/firmware/test_pal.py runs
 *
 * - a peer: it answers "hello" with "abc" and closes, and records what
 *   else a connection sends;
 * - a closed port, where nothing listens;
 * - a DNS server at port 53 that knows broker.test.
 *
 * The settings area gives the ports and the entropy's seed. Unity's lines
 * go to UART0; the run's exit code is the number of failures.
 */
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "area.h"
#include "board.h"
#include "board_net.h"
#include "iotc/iotc_json.h"
#include "iotc_log_ids.h"
#include "iotc_pal_freertos.h"
#include "test_entropy.h"
#include "unity.h"

enum {
    TAG_PEER_PORT = AREA_FIRST_OWN,     /* u32 */
    TAG_CLOSED_PORT                     /* u32 */
};

static iotc_pal_t pal;
static iotc_pal_freertos_config_t pc;
static uint16_t peer_port, closed_port;
static char logged[256];
static size_t logged_len;

void unity_putc(int c);
void unity_putc(int c)
{
    char ch = (char)c;

    board_write(&ch, 1);
}

static void capture_log(const char *s, size_t len)
{
    if (len > sizeof(logged) - 1U) {
        len = sizeof(logged) - 1U;
    }
    memcpy(logged, s, len);
    logged[len] = '\0';
    logged_len = len;
}

void setUp(void)
{
    memset(&pc, 0, sizeof(pc));
    pc.log_write = capture_log;
    pc.model = "SX100";
    pc.firmware = "1.2.3";
    pc.dns_timeout_ms = 500;
    pc.dns_tries = 3;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_pal_freertos_init(&pal, &pc));
}

void tearDown(void)
{
    iotc_pal_freertos_free(&pal);
}

static iotc_addr_t host(void)
{
    iotc_addr_t a = { 4, { 10, 0, 2, 2 } };

    return a;
}

/* Connect, waiting as the loop would. */
static int connect_to(uint16_t port)
{
    iotc_addr_t a = host();
    int r = IOTC_PAL_PENDING;

    TEST_ASSERT_EQUAL_INT(0, pal_sock_connect(&pal, &a, port));
    for (int i = 0; i < 50 && r == IOTC_PAL_PENDING; i++) {
        pal_wait(&pal, pal_now_ms(&pal) + 100U, IOTC_WAIT_WRITE);
        r = pal_sock_connect_poll(&pal);
    }
    return r;
}

/* Receive, waiting as the loop would: the first result that isn't
 * IOTC_PAL_WOULD_BLOCK. */
static int recv_waiting(uint8_t *buf, size_t len)
{
    int r = IOTC_PAL_WOULD_BLOCK;

    for (int i = 0; i < 50 && r == IOTC_PAL_WOULD_BLOCK; i++) {
        pal_wait(&pal, pal_now_ms(&pal) + 100U, IOTC_WAIT_READ);
        r = pal_sock_recv(&pal, buf, len);
    }
    return r;
}

/* --- The socket ------------------------------------------------------------ */

static void test_connects_and_carries_bytes_both_ways(void)
{
    uint8_t buf[16];

    TEST_ASSERT_EQUAL_INT(0, connect_to(peer_port));
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_WOULD_BLOCK, pal_sock_recv(&pal, buf, sizeof(buf)));   /* never blocks */
    TEST_ASSERT_EQUAL_INT(5, pal_sock_send(&pal, (const uint8_t *)"hello", 5));
    TEST_ASSERT_EQUAL_INT(3, recv_waiting(buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_MEMORY("abc", buf, 3);
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_CLOSED, recv_waiting(buf, sizeof(buf)));   /* the peer closed */
}

static void test_the_connection_itself_ends_the_wait(void)
{
    iotc_addr_t a = host();
    uint32_t start;

    TEST_ASSERT_EQUAL_INT(0, pal_sock_connect(&pal, &a, peer_port));
    start = pal_now_ms(&pal);
    pal_wait(&pal, start + 5000U, IOTC_WAIT_WRITE);   /* the connect handler, not a poll */
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start < 1000U);
    TEST_ASSERT_EQUAL_INT(0, pal_sock_connect_poll(&pal));
}

static void test_a_refused_connection_fails_in_the_poll(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR, connect_to(closed_port));
}

static void test_no_socket_is_an_error_not_a_crash(void)
{
    uint8_t b = 0;

    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR, pal_sock_send(&pal, &b, 1));
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR, pal_sock_recv(&pal, &b, 1));
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR, pal_sock_connect_poll(&pal));
    pal_sock_close(&pal);
}

static void test_an_ipv6_address_is_refused(void)
{
    iotc_addr_t a = { 6, { 0 } };

    a.addr[15] = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR, pal_sock_connect(&pal, &a, peer_port));
}

/* Closing at once still sends what was queued, then FIN: the peer records
 * "bye!!" and an orderly end (test_pal.py). */
static void test_a_close_lets_what_was_sent_go_out(void)
{
    uint32_t start;

    TEST_ASSERT_EQUAL_INT(0, connect_to(peer_port));
    TEST_ASSERT_EQUAL_INT(5, pal_sock_send(&pal, (const uint8_t *)"bye!!", 5));
    pal_sock_close(&pal);
    TEST_ASSERT_TRUE(iotc_pal_freertos_closing(&pal));
    start = pal_now_ms(&pal);
    while (iotc_pal_freertos_closing(&pal) && pal_now_ms(&pal) - start < 3000U) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    TEST_ASSERT_FALSE(iotc_pal_freertos_closing(&pal));
}

/* HLT-6: Plus-TCP's trace macro sees what goes out (pal/freertos/segments.h).
 * QEMU's network loses nothing. */
static void test_the_segments_are_counted(void)
{
    uint32_t before = 0;
    uint32_t sent = 0;
    uint32_t resent = 7;
    uint8_t buf[16];

    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_segments(&pal, &before, &resent));
    TEST_ASSERT_EQUAL_INT(0, connect_to(peer_port));
    TEST_ASSERT_EQUAL_INT(5, pal_sock_send(&pal, (const uint8_t *)"hello", 5));
    TEST_ASSERT_EQUAL_INT(3, recv_waiting(buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_segments(&pal, &sent, &resent));
    TEST_ASSERT_EQUAL_UINT32(before + 1U, sent);
    TEST_ASSERT_EQUAL_UINT32(0, resent);
}

/* --- Waiting and waking ---------------------------------------------------- */

static void test_the_wait_ends_at_its_deadline(void)
{
    uint32_t start = pal_now_ms(&pal);

    pal_wait(&pal, start + 50U, 0);
    TEST_ASSERT_UINT32_WITHIN(20, 60, pal_now_ms(&pal) - start);
}

static void test_a_deadline_already_past_doesnt_wait(void)
{
    uint32_t start = pal_now_ms(&pal);

    pal_wait(&pal, start - 1000U, 0);
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start < 20U);
}

static void wake_later(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(20));
    pal_wake(&pal);
    vTaskDelete(NULL);
}

static void test_a_wake_from_another_task_ends_the_wait(void)
{
    uint32_t start = pal_now_ms(&pal);

    TEST_ASSERT_EQUAL_INT(pdPASS, xTaskCreate(wake_later, "waker", 256, NULL, tskIDLE_PRIORITY + 1, NULL));
    pal_wait(&pal, start + 5000U, 0);
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start < 1000U);
}

static void test_a_wake_ends_a_wait_on_the_socket_too(void)
{
    uint32_t start;

    TEST_ASSERT_EQUAL_INT(0, connect_to(peer_port));
    start = pal_now_ms(&pal);
    TEST_ASSERT_EQUAL_INT(pdPASS, xTaskCreate(wake_later, "waker", 256, NULL, tskIDLE_PRIORITY + 1, NULL));
    pal_wait(&pal, start + 5000U, IOTC_WAIT_READ);   /* the peer sends nothing until "hello" */
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start < 1000U);
}

static void test_a_wake_before_the_wait_isnt_lost_and_counts_once(void)
{
    uint32_t start = pal_now_ms(&pal);

    pal_wake(&pal);
    pal_wake(&pal);
    pal_wait(&pal, start + 5000U, 0);
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start < 1000U);
    start = pal_now_ms(&pal);
    pal_wait(&pal, start + 50U, 0);   /* both wakes were used up */
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start >= 40U);
}

/* --- Name resolution --------------------------------------------------------- */

static int resolve_waiting(const char *name, iotc_addr_t *a)
{
    int r;

    TEST_ASSERT_EQUAL_INT(0, pal_resolve_start(&pal, name));
    r = pal_resolve_poll(&pal, a);
    for (int i = 0; i < 50 && r == IOTC_PAL_PENDING; i++) {
        pal_wait(&pal, pal_now_ms(&pal) + 100U, 0);   /* the answer wakes the wait */
        r = pal_resolve_poll(&pal, a);
    }
    return r;
}

static void test_an_address_resolves_at_once(void)
{
    iotc_addr_t a;

    TEST_ASSERT_EQUAL_INT(0, pal_resolve_start(&pal, "192.0.2.7"));
    TEST_ASSERT_EQUAL_INT(0, pal_resolve_poll(&pal, &a));
    TEST_ASSERT_EQUAL_UINT8(4, a.family);
    TEST_ASSERT_EQUAL_UINT8(192, a.addr[0]);
    TEST_ASSERT_EQUAL_UINT8(7, a.addr[3]);
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR, pal_resolve_start(&pal, "::1"));   /* IPv4 only */
}

static void test_a_name_resolves_through_the_loop(void)
{
    iotc_addr_t a;
    uint32_t took = UINT32_MAX;

    /* Woken by the answer, not by asking again. Plus-TCP can lose an answer
     * that comes quickly (docs/upstream-issues.md, UP-11), and the PAL then
     * asks again: so one of three lookups must be quick, and each right. */
    for (int i = 0; i < 3 && took >= 1000U; i++) {
        uint32_t start = pal_now_ms(&pal);

        TEST_ASSERT_EQUAL_INT(0, resolve_waiting("broker.test", &a));
        took = pal_now_ms(&pal) - start;
    }
    TEST_ASSERT_TRUE(took < 1000U);
    TEST_ASSERT_EQUAL_UINT8(4, a.family);
    TEST_ASSERT_EQUAL_UINT8(192, a.addr[0]);
    TEST_ASSERT_EQUAL_UINT8(0, a.addr[1]);
    TEST_ASSERT_EQUAL_UINT8(2, a.addr[2]);
    TEST_ASSERT_EQUAL_UINT8(10, a.addr[3]);
}

static void test_a_long_name_resolves(void)
{
    iotc_addr_t a;

    /* Longer than Plus-TCP's cache allows a name, which is off. */
    TEST_ASSERT_EQUAL_INT(0, resolve_waiting("a-rather-long-device-endpoint-name.iot.region-1.broker.test", &a));
    TEST_ASSERT_EQUAL_UINT8(11, a.addr[3]);
}

static void test_an_unknown_name_fails(void)
{
    iotc_addr_t a;

    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR, resolve_waiting("nowhere.test", &a));
}

static void test_a_new_lookup_replaces_one_under_way(void)
{
    iotc_addr_t a;

    TEST_ASSERT_EQUAL_INT(0, pal_resolve_start(&pal, "nowhere.test"));
    TEST_ASSERT_EQUAL_INT(0, resolve_waiting("broker.test", &a));
    TEST_ASSERT_EQUAL_UINT8(10, a.addr[3]);
}

/* --- The rest ------------------------------------------------------------------ */

static void test_random_bytes_differ(void)
{
    uint8_t a[16];
    uint8_t b[16];

    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_random(&pal, a, sizeof(a)));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_random(&pal, b, sizeof(b)));
    TEST_ASSERT_TRUE(memcmp(a, b, sizeof(a)) != 0);
}

static void test_the_wall_clock_is_unknown_until_set(void)
{
    int64_t now = 0;

    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, pal_wall_time(&pal, &now));
    iotc_pal_freertos_set_time(&pal, 1767225600);
    vTaskDelay(pdMS_TO_TICKS(1100));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_wall_time(&pal, &now));
    TEST_ASSERT_EQUAL_INT64(1767225601, now);
}

static unsigned long fake_list(void **functions)
{
    static int list;

    *functions = &list;
    return 0;
}

static void test_the_token_is_the_linked_library(void)
{
    void *functions = NULL;

    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, pal_pkcs11(&pal, NULL, &functions));
    TEST_ASSERT_NULL(functions);
    pal.cfg.pkcs11_get_function_list = fake_list;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_pkcs11(&pal, NULL, &functions));
    TEST_ASSERT_NOT_NULL(functions);
}

static void test_the_log_is_a_compact_line(void)
{
    const iotc_log_field_t f[2] = {
        { IOTC_KEY_STATE, IOTC_FIELD_NAME, { .u32 = 5 } },
        { IOTC_KEY_REASON, IOTC_FIELD_NAME, { .u32 = 0 } },
    };
    const iotc_log_event_t e = { IOTC_LOG_INFO, IOTC_LOG_CONN_STATE, f, 2 };

    pal_log(&pal, &e);
    TEST_ASSERT_EQUAL_STRING("~I 0102 2=5 3=0\n", logged);
}

static void test_the_device_info_has_the_model_and_firmware(void)
{
    char buf[64];
    iotc_json_writer_t w;
    size_t len;

    iotc_json_begin(&w, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_device_info(&pal, &w));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_finish(&w, &len));
    TEST_ASSERT_EQUAL_STRING_LEN("{\"model\":\"SX100\",\"fw\":\"1.2.3\"}", buf, len);
}

static void test_the_device_info_has_the_boot_reason_once_told(void)
{
    char buf[96];
    iotc_json_writer_t w;
    size_t len;

    iotc_pal_freertos_set_boot_reason(&pal, "reset");
    iotc_json_begin(&w, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_device_info(&pal, &w));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_finish(&w, &len));
    TEST_ASSERT_EQUAL_size_t(56, len);
    TEST_ASSERT_EQUAL_STRING_LEN("{\"model\":\"SX100\",\"fw\":\"1.2.3\",\"boot\":{\"reason\":\"reset\"}}", buf, len);
    iotc_pal_freertos_set_boot_reason(&pal, NULL);
}

/* The least the heap ever had free (HLT-9): less once more was taken,
 * and it stays so when that is given back. */
static size_t least_free(void)
{
    char buf[64];
    char want[64];
    iotc_json_writer_t w;
    size_t least = xPortGetMinimumEverFreeHeapSize();
    size_t len;

    iotc_json_begin(&w, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_health(&pal, &w));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_finish(&w, &len));
    (void)snprintf(want, sizeof(want), "{\"free_memory_min\":%lu}", (unsigned long)least);
    TEST_ASSERT_EQUAL_size_t(strlen(want), len);
    TEST_ASSERT_EQUAL_STRING_LEN(want, buf, len);
    return least;
}

static void test_the_health_part_has_the_least_free_memory(void)
{
    size_t before = least_free();
    void *taken = pvPortMalloc(xPortGetFreeHeapSize() - before / 2U);

    TEST_ASSERT_NOT_NULL(taken);
    vPortFree(taken);
    TEST_ASSERT_TRUE(least_free() < before);
}

static void test_task(void *arg)
{
    (void)arg;
    if (!board_net_wait_up(5000)) {
        board_write("test_pal: no network\n", 21);
        board_exit(2);
    }
    UNITY_BEGIN();
    RUN_TEST(test_connects_and_carries_bytes_both_ways);
    RUN_TEST(test_the_connection_itself_ends_the_wait);
    RUN_TEST(test_a_refused_connection_fails_in_the_poll);
    RUN_TEST(test_no_socket_is_an_error_not_a_crash);
    RUN_TEST(test_an_ipv6_address_is_refused);
    RUN_TEST(test_a_close_lets_what_was_sent_go_out);
    RUN_TEST(test_the_segments_are_counted);
    RUN_TEST(test_the_wait_ends_at_its_deadline);
    RUN_TEST(test_a_deadline_already_past_doesnt_wait);
    RUN_TEST(test_a_wake_from_another_task_ends_the_wait);
    RUN_TEST(test_a_wake_ends_a_wait_on_the_socket_too);
    RUN_TEST(test_a_wake_before_the_wait_isnt_lost_and_counts_once);
    RUN_TEST(test_an_address_resolves_at_once);
    RUN_TEST(test_a_name_resolves_through_the_loop);
    RUN_TEST(test_a_long_name_resolves);
    RUN_TEST(test_an_unknown_name_fails);
    RUN_TEST(test_a_new_lookup_replaces_one_under_way);
    RUN_TEST(test_random_bytes_differ);
    RUN_TEST(test_the_wall_clock_is_unknown_until_set);
    RUN_TEST(test_the_token_is_the_linked_library);
    RUN_TEST(test_the_log_is_a_compact_line);
    RUN_TEST(test_the_device_info_has_the_model_and_firmware);
    RUN_TEST(test_the_device_info_has_the_boot_reason_once_told);
    RUN_TEST(test_the_health_part_has_the_least_free_memory);
    board_exit(UNITY_END());
}

int main(void)
{
    static const board_net_t net = {
        { 10, 0, 2, 15 }, { 255, 255, 255, 0 }, { 10, 0, 2, 2 }, { 10, 0, 2, 2 }
    };
    area_t settings;
    const uint8_t *seed;
    size_t seed_len;

    if (!area_open(&settings, iotc_settings_area, AREA_BOARD_SIZE, AREA_SETTINGS_MAGIC) ||
        !area_get(&settings, AREA_SEED, &seed, &seed_len)) {
        board_write("test_pal: no settings\n", 22);
        return 2;
    }
    iotc_test_entropy_seed(seed, seed_len);
    peer_port = (uint16_t)area_u32(&settings, TAG_PEER_PORT, 0);
    closed_port = (uint16_t)area_u32(&settings, TAG_CLOSED_PORT, 0);
    if (!board_net_start(&net) ||
        xTaskCreate(test_task, "test", 2048, NULL, tskIDLE_PRIORITY + 2, NULL) != pdPASS) {
        return 2;
    }
    vTaskStartScheduler();
    return 2;
}
