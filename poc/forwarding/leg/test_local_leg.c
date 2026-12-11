/*
 * PoC-3, option C: unit tests of the local leg (local_leg.c), on bytes
 * alone: no socket, no clock, no broker.
 */
#include <string.h>

#include "local_leg.h"
#include "unity.h"

#define T0 1000U

static ll_t leg;
static ll_msg_t got[8];
static uint8_t got_payload[8][64];
static int n_got;
static int n_ready;
static bool last_session;

static void on_message(void *ctx, const ll_msg_t *m)
{
    (void)ctx;
    if (n_got < 8) {
        got[n_got] = *m;
        memcpy(got_payload[n_got], m->payload, m->payload_len < 64 ? m->payload_len : 64);
        got[n_got].payload = got_payload[n_got];
        got[n_got].topic = NULL;   /* points into the receive buffer */
    }
    n_got++;
}

static void on_ready(void *ctx, bool session_present)
{
    (void)ctx;
    n_ready++;
    last_session = session_present;
}

static ll_config_t config(uint16_t receive_max)
{
    return (ll_config_t){ .client_id = "fwd", .filter = "cloud/out/#", .session_expiry_s = 3600,
                          .receive_max = receive_max, .keep_alive_s = 10, .on_message = on_message,
                          .on_ready = on_ready };
}

void setUp(void)
{
    ll_config_t c = config(4);

    ll_init(&leg, &c);
    n_got = 0;
    n_ready = 0;
    last_session = false;
}

void tearDown(void)
{
}

static ll_err_t feed(const uint8_t *b, size_t n, uint32_t now)
{
    size_t room;
    uint8_t *p = ll_rx_space(&leg, &room);

    TEST_ASSERT_TRUE(n <= room);
    memcpy(p, b, n);
    return ll_received(&leg, n, now);
}

static size_t take_tx(uint8_t *out, size_t cap)
{
    size_t n;
    const uint8_t *p = ll_tx(&leg, &n);

    TEST_ASSERT_TRUE(n <= cap);
    memcpy(out, p, n);
    ll_sent(&leg, n);
    return n;
}

static size_t publish(uint8_t *b, uint8_t qos, uint16_t id, const char *topic, const char *payload, bool dup)
{
    size_t tl = strlen(topic), pl = strlen(payload);
    size_t rl = 2U + tl + (qos != 0U ? 2U : 0U) + 1U + pl;
    size_t i = 0;

    b[i++] = (uint8_t)(0x30U | (dup ? 0x08U : 0U) | (uint8_t)(qos << 1));
    b[i++] = (uint8_t)rl;   /* the tests' packets are short */
    b[i++] = (uint8_t)(tl >> 8);
    b[i++] = (uint8_t)tl;
    memcpy(&b[i], topic, tl);
    i += tl;
    if (qos != 0U) {
        b[i++] = (uint8_t)(id >> 8);
        b[i++] = (uint8_t)id;
    }
    b[i++] = 0;   /* no properties */
    memcpy(&b[i], payload, pl);
    return i + pl;
}

static const uint8_t CONNACK_NEW[] = { 0x20, 0x03, 0x00, 0x00, 0x00 };
static const uint8_t CONNACK_RESUMED[] = { 0x20, 0x03, 0x01, 0x00, 0x00 };
static const uint8_t SUBACK_OK[] = { 0x90, 0x04, 0x00, 0x01, 0x00, 0x01 };

static void open_ready(void)
{
    uint8_t out[LL_TX_MAX];

    TEST_ASSERT_EQUAL(LL_OK, ll_open(&leg, T0));
    (void)take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL(LL_OK, feed(CONNACK_RESUMED, sizeof(CONNACK_RESUMED), T0));
    TEST_ASSERT_EQUAL(LL_READY, leg.state);
}

/* Where `needle` is in `hay`, or NULL. */
static const uint8_t *find_bytes(const uint8_t *hay, size_t n, const uint8_t *needle, size_t m)
{
    for (size_t i = 0; i + m <= n; i++) {
        if (memcmp(&hay[i], needle, m) == 0) {
            return &hay[i];
        }
    }
    return NULL;
}

static void test_connect_resumes_with_the_window_as_receive_maximum(void)
{
    uint8_t out[LL_TX_MAX];
    size_t n;
    static const uint8_t receive_max[] = { 0x21, 0x00, 0x04 };
    static const uint8_t expiry[] = { 0x11, 0x00, 0x00, 0x0E, 0x10 };

    TEST_ASSERT_EQUAL(LL_OK, ll_open(&leg, T0));
    n = take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL_HEX8(0x10, out[0]);
    TEST_ASSERT_EQUAL_HEX8(5, out[8]);             /* protocol level */
    TEST_ASSERT_EQUAL_HEX8(0x00, out[9] & 0x02U);  /* Clean Start 0 */
    TEST_ASSERT_NOT_NULL(find_bytes(out, n, receive_max, sizeof(receive_max)));
    TEST_ASSERT_NOT_NULL(find_bytes(out, n, expiry, sizeof(expiry)));
    TEST_ASSERT_NOT_NULL(find_bytes(out, n, (const uint8_t *)"fwd", 3));
    TEST_ASSERT_EQUAL(LL_CONNECTING, leg.state);
}

static void test_no_session_subscribes_then_ready(void)
{
    uint8_t out[LL_TX_MAX];
    size_t n;

    TEST_ASSERT_EQUAL(LL_OK, ll_open(&leg, T0));
    (void)take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL(LL_OK, feed(CONNACK_NEW, sizeof(CONNACK_NEW), T0));
    TEST_ASSERT_EQUAL(LL_SUBSCRIBING, leg.state);
    TEST_ASSERT_EQUAL(1, n_ready);
    TEST_ASSERT_FALSE(last_session);
    n = take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL_HEX8(0x82, out[0]);
    TEST_ASSERT_EQUAL_HEX8(0x01, out[3]);   /* packet id 1 */
    TEST_ASSERT_NOT_NULL(find_bytes(out, n, (const uint8_t *)"cloud/out/#", 11));
    TEST_ASSERT_EQUAL_HEX8(0x09, out[n - 1]);   /* QoS 1, Retain As Published (3.8.3.1) */
    TEST_ASSERT_EQUAL(LL_OK, feed(SUBACK_OK, sizeof(SUBACK_OK), T0));
    TEST_ASSERT_EQUAL(LL_READY, leg.state);
}

static void test_session_present_needs_no_subscribe(void)
{
    open_ready();
    TEST_ASSERT_TRUE(last_session);
    TEST_ASSERT_EQUAL(0, leg.tx_len);
}

static void test_qos1_is_acknowledged_only_when_asked(void)
{
    uint8_t b[64], out[16];
    size_t n;
    static const uint8_t puback[] = { 0x40, 0x02, 0x00, 0x07 };

    open_ready();
    n = publish(b, 1, 7, "cloud/out/a", "hello", false);
    TEST_ASSERT_EQUAL(LL_OK, feed(b, n, T0));
    TEST_ASSERT_EQUAL(1, n_got);
    TEST_ASSERT_EQUAL(7, got[0].packet_id);
    TEST_ASSERT_EQUAL(1, got[0].qos);
    TEST_ASSERT_EQUAL_MEMORY("hello", got[0].payload, 5);
    TEST_ASSERT_EQUAL(0, leg.tx_len);   /* nothing until the cloud has it */
    TEST_ASSERT_EQUAL(1, leg.unacked);
    TEST_ASSERT_EQUAL(LL_OK, ll_ack(&leg, 7, T0));
    TEST_ASSERT_EQUAL(sizeof(puback), take_tx(out, sizeof(out)));
    TEST_ASSERT_EQUAL_MEMORY(puback, out, sizeof(puback));
    TEST_ASSERT_EQUAL(0, leg.unacked);
}

static void test_qos0_needs_no_acknowledgement(void)
{
    uint8_t b[64];
    size_t n;

    open_ready();
    n = publish(b, 0, 0, "cloud/out/s", "x", false);
    TEST_ASSERT_EQUAL(LL_OK, feed(b, n, T0));
    TEST_ASSERT_EQUAL(1, n_got);
    TEST_ASSERT_EQUAL(0, got[0].packet_id);
    TEST_ASSERT_EQUAL(0, leg.unacked);
    TEST_ASSERT_EQUAL(LL_E_ARG, ll_ack(&leg, 1, T0));
}

static void test_bytes_one_at_a_time_and_packets_together(void)
{
    uint8_t b[128];
    size_t n;

    open_ready();
    n = publish(b, 1, 1, "cloud/out/a", "one", false);
    n += publish(&b[n], 1, 2, "cloud/out/b", "two", true);
    for (size_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL(LL_OK, feed(&b[i], 1, T0));
    }
    TEST_ASSERT_EQUAL(2, n_got);
    TEST_ASSERT_TRUE(got[1].dup);
    n_got = 0;
    leg.unacked = 0;
    TEST_ASSERT_EQUAL(LL_OK, feed(b, n, T0));
    TEST_ASSERT_EQUAL(2, n_got);
    TEST_ASSERT_EQUAL(0, leg.rx_len);
}

static void test_more_than_receive_maximum_ends_the_connection(void)
{
    uint8_t b[64];
    size_t n;

    open_ready();
    for (uint16_t id = 1; id <= 4; id++) {
        n = publish(b, 1, id, "cloud/out/a", "x", false);
        TEST_ASSERT_EQUAL(LL_OK, feed(b, n, T0));
    }
    n = publish(b, 1, 5, "cloud/out/a", "x", false);
    TEST_ASSERT_EQUAL(LL_E_OVERRUN, feed(b, n, T0));
    TEST_ASSERT_EQUAL(LL_IDLE, leg.state);
    TEST_ASSERT_EQUAL(LL_E_OVERRUN, leg.error);
}

static void test_refusals(void)
{
    static const uint8_t refused[] = { 0x20, 0x03, 0x00, 0x87, 0x00 };
    static const uint8_t suback_failed[] = { 0x90, 0x04, 0x00, 0x01, 0x00, 0x80 };
    uint8_t out[LL_TX_MAX];

    TEST_ASSERT_EQUAL(LL_OK, ll_open(&leg, T0));
    TEST_ASSERT_EQUAL(LL_E_REFUSED, feed(refused, sizeof(refused), T0));
    TEST_ASSERT_EQUAL(LL_IDLE, leg.state);

    TEST_ASSERT_EQUAL(LL_OK, ll_open(&leg, T0));
    (void)take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL(LL_OK, feed(CONNACK_NEW, sizeof(CONNACK_NEW), T0));
    TEST_ASSERT_EQUAL(LL_E_REFUSED, feed(suback_failed, sizeof(suback_failed), T0));
}

static void test_out_of_order_and_unknown_packets(void)
{
    uint8_t b[64];
    size_t n = publish(b, 1, 1, "cloud/out/a", "x", false);
    static const uint8_t suback_wrong_id[] = { 0x90, 0x04, 0x00, 0x02, 0x00, 0x01 };
    static const uint8_t connect[] = { 0x10, 0x00 };

    TEST_ASSERT_EQUAL(LL_OK, ll_open(&leg, T0));
    TEST_ASSERT_EQUAL(LL_E_PROTOCOL, feed(b, n, T0));   /* PUBLISH before CONNACK */

    TEST_ASSERT_EQUAL(LL_OK, ll_open(&leg, T0));
    leg.tx_len = 0;
    TEST_ASSERT_EQUAL(LL_OK, feed(CONNACK_NEW, sizeof(CONNACK_NEW), T0));
    TEST_ASSERT_EQUAL(LL_E_PROTOCOL, feed(suback_wrong_id, sizeof(suback_wrong_id), T0));

    open_ready();
    TEST_ASSERT_EQUAL(LL_E_PROTOCOL, feed(CONNACK_NEW, sizeof(CONNACK_NEW), T0));   /* a second CONNACK */
    open_ready();
    TEST_ASSERT_EQUAL(LL_E_PROTOCOL, feed(connect, sizeof(connect), T0));
}

static void test_qos2_is_a_protocol_error(void)
{
    uint8_t b[64];
    size_t n;

    open_ready();
    n = publish(b, 2, 1, "cloud/out/a", "x", false);
    TEST_ASSERT_EQUAL(LL_E_PROTOCOL, feed(b, n, T0));
}

static void test_larger_than_the_buffer(void)
{
    /* PUBLISH announcing 2^21 bytes: larger than Maximum Packet Size. */
    static const uint8_t huge[] = { 0x30, 0x80, 0x80, 0x80, 0x01 };

    open_ready();
    TEST_ASSERT_EQUAL(LL_E_TOO_LARGE, feed(huge, sizeof(huge), T0));
}

static void test_bad_remaining_length(void)
{
    static const uint8_t bad[] = { 0x30, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F };

    open_ready();
    TEST_ASSERT_EQUAL(LL_E_PROTOCOL, feed(bad, sizeof(bad), T0));
}

static void test_keep_alive(void)
{
    static const uint8_t pingresp[] = { 0xD0, 0x00 };
    uint8_t out[8];
    uint32_t next = 0;

    open_ready();
    TEST_ASSERT_EQUAL(LL_OK, ll_tick(&leg, T0 + 5000U, &next));
    TEST_ASSERT_EQUAL_UINT32(T0 + 10000U, next);
    TEST_ASSERT_EQUAL(0, leg.tx_len);
    TEST_ASSERT_EQUAL(LL_OK, ll_tick(&leg, T0 + 10000U, &next));
    TEST_ASSERT_EQUAL(2, take_tx(out, sizeof(out)));
    TEST_ASSERT_EQUAL_HEX8(0xC0, out[0]);
    TEST_ASSERT_EQUAL(LL_OK, feed(pingresp, sizeof(pingresp), T0 + 10010U));
    TEST_ASSERT_EQUAL(LL_OK, ll_tick(&leg, T0 + 20000U, &next));   /* the next PINGREQ */
    TEST_ASSERT_EQUAL(LL_E_TIMEOUT, ll_tick(&leg, T0 + 30000U, &next));   /* no PINGRESP */
    TEST_ASSERT_EQUAL(LL_IDLE, leg.state);
}

static void test_connack_timeout(void)
{
    uint32_t next = 0;

    TEST_ASSERT_EQUAL(LL_OK, ll_open(&leg, T0));
    TEST_ASSERT_EQUAL(LL_OK, ll_tick(&leg, T0 + 100U, &next));
    TEST_ASSERT_EQUAL_UINT32(T0 + LL_CONNECT_TIMEOUT_MS, next);
    TEST_ASSERT_EQUAL(LL_E_TIMEOUT, ll_tick(&leg, T0 + LL_CONNECT_TIMEOUT_MS, &next));
}

static void test_server_disconnect_and_ours(void)
{
    static const uint8_t disconnect[] = { 0xE0, 0x00 };
    uint8_t out[8];

    open_ready();
    TEST_ASSERT_EQUAL(LL_OK, ll_disconnect(&leg));
    TEST_ASSERT_EQUAL(4, take_tx(out, sizeof(out)));   /* reason 0, no properties */
    TEST_ASSERT_EQUAL_HEX8(0xE0, out[0]);
    TEST_ASSERT_EQUAL_HEX8(0x00, out[2]);
    TEST_ASSERT_EQUAL(LL_E_SERVER, feed(disconnect, sizeof(disconnect), T0));
}

static void test_close_forgets_the_unacknowledged(void)
{
    uint8_t b[64];
    size_t n;

    open_ready();
    n = publish(b, 1, 3, "cloud/out/a", "x", false);
    TEST_ASSERT_EQUAL(LL_OK, feed(b, n, T0));
    ll_close(&leg, LL_OK);
    TEST_ASSERT_EQUAL(LL_E_ARG, ll_ack(&leg, 3, T0));
    open_ready();
    TEST_ASSERT_EQUAL(0, leg.unacked);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_connect_resumes_with_the_window_as_receive_maximum);
    RUN_TEST(test_no_session_subscribes_then_ready);
    RUN_TEST(test_session_present_needs_no_subscribe);
    RUN_TEST(test_qos1_is_acknowledged_only_when_asked);
    RUN_TEST(test_qos0_needs_no_acknowledgement);
    RUN_TEST(test_bytes_one_at_a_time_and_packets_together);
    RUN_TEST(test_more_than_receive_maximum_ends_the_connection);
    RUN_TEST(test_refusals);
    RUN_TEST(test_out_of_order_and_unknown_packets);
    RUN_TEST(test_qos2_is_a_protocol_error);
    RUN_TEST(test_larger_than_the_buffer);
    RUN_TEST(test_bad_remaining_length);
    RUN_TEST(test_keep_alive);
    RUN_TEST(test_connack_timeout);
    RUN_TEST(test_server_disconnect_and_ours);
    RUN_TEST(test_close_forgets_the_unacknowledged);
    return UNITY_END();
}
