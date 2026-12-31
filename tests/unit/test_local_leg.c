/*
 * The forwarder's local leg (src/fwd/local_leg.c) on bytes alone: no
 * socket, no clock, no broker. From PoC-3's tests, with the down
 * direction and the broker's limits.
 */
#include <string.h>

#include "local_leg.h"
#include "unity.h"

#define T0 1000U
#define OUT_MAX 3U

static iotc_leg_t leg;
static iotc_leg_config_t cfg;
static uint8_t rx[256];
static uint8_t tx[IOTC_LEG_TX_SPARE + 128U];
static uint16_t out_ids[OUT_MAX];
static iotc_leg_msg_t got[8];
static uint8_t got_payload[8][64];
static int n_got;
static iotc_props_t got_props[8];
static bool got_has_props[8];
static char got_ct[8][32];
static int n_session;
static bool last_session;
static uint16_t pubacked[8];
static uint8_t puback_reason[8];
static int n_pubacked;

static void on_message(void *ctx, const iotc_leg_msg_t *m)
{
    (void)ctx;
    if (n_got < 8) {
        got[n_got] = *m;
        memcpy(got_payload[n_got], m->payload, m->payload_len < 64U ? m->payload_len : 64U);
        got[n_got].payload = got_payload[n_got];
        got[n_got].topic = NULL;   /* points into the receive buffer */
        got_has_props[n_got] = m->props != NULL;
        if (m->props != NULL) {
            got_props[n_got] = *m->props;
            if (m->props->content_type != NULL) {
                memcpy(got_ct[n_got], m->props->content_type,
                       m->props->content_type_len < 31U ? m->props->content_type_len : 31U);
                got_props[n_got].content_type = got_ct[n_got];
            }
        }
        got[n_got].props = NULL;
    }
    n_got++;
}

static void on_session(void *ctx, bool session_present)
{
    (void)ctx;
    n_session++;
    last_session = session_present;
}

static void on_puback(void *ctx, uint16_t packet_id, uint8_t reason)
{
    (void)ctx;
    if (n_pubacked < 8) {
        pubacked[n_pubacked] = packet_id;
        puback_reason[n_pubacked] = reason;
    }
    n_pubacked++;
}

void setUp(void)
{
    memset(&cfg, 0, sizeof(cfg));
    cfg.client_id = "fwd";
    cfg.filter = "cloud/out/#";
    cfg.session_expiry_s = 3600;
    cfg.keep_alive_s = 10;
    cfg.receive_max = 4;
    cfg.out_max = OUT_MAX;
    cfg.rx = rx;
    cfg.rx_size = sizeof(rx);
    cfg.tx = tx;
    cfg.tx_size = sizeof(tx);
    cfg.out_ids = out_ids;
    cfg.on_message = on_message;
    cfg.on_session = on_session;
    cfg.on_puback = on_puback;
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_init(&leg, &cfg));
    n_got = 0;
    memset(got_ct, 0, sizeof(got_ct));
    n_session = 0;
    last_session = false;
    n_pubacked = 0;
}

void tearDown(void)
{
}

static iotc_leg_status_t feed(const uint8_t *b, size_t n, uint32_t now)
{
    size_t room;
    uint8_t *p = iotc_leg_rx_space(&leg, &room);

    TEST_ASSERT_TRUE(n <= room);
    memcpy(p, b, n);
    return iotc_leg_received(&leg, n, now);
}

static size_t take_tx(uint8_t *out, size_t cap)
{
    size_t n;
    const uint8_t *p = iotc_leg_tx(&leg, &n);

    TEST_ASSERT_TRUE(n <= cap);
    memcpy(out, p, n);
    iotc_leg_sent(&leg, n);
    return n;
}

static size_t pending_tx(void)
{
    size_t n;

    (void)iotc_leg_tx(&leg, &n);
    return n;
}

/* A broker's PUBLISH, with no properties. */
static size_t publish(uint8_t *b, uint8_t qos, uint16_t id, const char *topic, const char *payload, bool dup)
{
    size_t tl = strlen(topic);
    size_t pl = strlen(payload);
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

/* A CONNACK with these properties. */
static size_t connack(uint8_t *b, bool session_present, const uint8_t *props, size_t n_props)
{
    b[0] = 0x20;
    b[1] = (uint8_t)(3U + n_props);
    b[2] = session_present ? 0x01U : 0x00U;
    b[3] = 0x00;
    b[4] = (uint8_t)n_props;
    memcpy(&b[5], props, n_props);
    return 5U + n_props;
}

static const uint8_t CONNACK_NEW[] = { 0x20, 0x03, 0x00, 0x00, 0x00 };
static const uint8_t CONNACK_RESUMED[] = { 0x20, 0x03, 0x01, 0x00, 0x00 };
static const uint8_t SUBACK_OK[] = { 0x90, 0x04, 0x00, 0x01, 0x00, 0x01 };

static void open_with(const uint8_t *ack, size_t n)
{
    uint8_t out[sizeof(tx)];

    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    (void)take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(ack, n, T0));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_READY, leg.state);
}

static void open_ready(void)
{
    open_with(CONNACK_RESUMED, sizeof(CONNACK_RESUMED));
}

/* Where needle is in hay, or NULL. */
static const uint8_t *find_bytes(const uint8_t *hay, size_t n, const uint8_t *needle, size_t m)
{
    for (size_t i = 0; i + m <= n; i++) {
        if (memcmp(&hay[i], needle, m) == 0) {
            return &hay[i];
        }
    }
    return NULL;
}

static iotc_leg_msg_t down_msg(uint8_t qos, uint16_t packet_id)
{
    static const uint8_t payload[] = "on";
    iotc_leg_msg_t m;

    memset(&m, 0, sizeof(m));
    m.qos = qos;
    m.packet_id = packet_id;
    m.topic = "cloud/in/valve";
    m.topic_len = 14;
    m.payload = payload;
    m.payload_len = 2;
    return m;
}

static void puback_from_broker(uint16_t id, uint8_t reason, uint32_t now)
{
    /* Remaining Length 2, the short form, for Success (MQTT 5, 3.4.2.1). */
    const uint8_t b[] = { 0x40, reason == 0U ? 0x02U : 0x03U, (uint8_t)(id >> 8), (uint8_t)id, reason };

    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(b, reason == 0U ? 4U : 5U, now));
}

/* --- The configuration ------------------------------------------------------ */

static void test_a_configuration_that_cant_work_is_refused(void)
{
    iotc_leg_config_t c = cfg;

    c.out_ids = NULL;
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_init(&leg, &c));
    c = cfg;
    c.receive_max = 0;
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_init(&leg, &c));
    c = cfg;
    c.out_max = 0;
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_init(&leg, &c));
    c = cfg;
    c.tx_size = IOTC_LEG_TX_SPARE - 1U;
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_init(&leg, &c));
    c = cfg;
    c.filter = NULL;
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_init(&leg, &c));
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_init(&leg, NULL));
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_open(&leg, T0));   /* a refused leg doesn't open */
}

/* --- Connecting ----------------------------------------------------------- */

static void test_connect_resumes_with_the_window_and_the_buffer_as_limits(void)
{
    uint8_t out[sizeof(tx)];
    size_t n;
    static const uint8_t receive_max[] = { 0x21, 0x00, 0x04 };
    static const uint8_t expiry[] = { 0x11, 0x00, 0x00, 0x0E, 0x10 };
    static const uint8_t max_packet[] = { 0x27, 0x00, 0x00, 0x01, 0x00 };

    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    n = take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL_HEX8(0x10, out[0]);
    TEST_ASSERT_EQUAL_HEX8(5, out[8]);              /* protocol level */
    TEST_ASSERT_EQUAL_HEX8(0x00, out[9] & 0x02U);   /* Clean Start 0 */
    TEST_ASSERT_EQUAL_HEX8(0x00, out[9] & 0xC0U);   /* no user name or password */
    TEST_ASSERT_NOT_NULL(find_bytes(out, n, receive_max, sizeof(receive_max)));
    TEST_ASSERT_NOT_NULL(find_bytes(out, n, expiry, sizeof(expiry)));
    TEST_ASSERT_NOT_NULL(find_bytes(out, n, max_packet, sizeof(max_packet)));   /* rx_size, 256 */
    TEST_ASSERT_NOT_NULL(find_bytes(out, n, (const uint8_t *)"fwd", 3));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_CONNECTING, leg.state);
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_open(&leg, T0));   /* already open */
}

static void test_connect_carries_the_credentials(void)
{
    uint8_t out[sizeof(tx)];
    size_t n;

    cfg.username = "iotc-forwarder";
    cfg.password = "s3cret";
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_init(&leg, &cfg));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    n = take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL_HEX8(0xC0, out[9] & 0xC0U);   /* user name and password flags */
    TEST_ASSERT_NOT_NULL(find_bytes(out, n, (const uint8_t *)"iotc-forwarder", 14));
    TEST_ASSERT_NOT_NULL(find_bytes(out, n, (const uint8_t *)"s3cret", 6));
}

static void test_no_session_subscribes_then_session(void)
{
    uint8_t out[sizeof(tx)];
    size_t n;

    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    (void)take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(CONNACK_NEW, sizeof(CONNACK_NEW), T0));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_SUBSCRIBING, leg.state);
    TEST_ASSERT_EQUAL(1, n_session);
    TEST_ASSERT_FALSE(last_session);
    n = take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL_HEX8(0x82, out[0]);
    TEST_ASSERT_EQUAL_HEX8(0x01, out[3]);   /* packet ID 1 */
    TEST_ASSERT_NOT_NULL(find_bytes(out, n, (const uint8_t *)"cloud/out/#", 11));
    /* QoS 1, Retain As Published, Retain Handling 1 (MQTT 5, 3.8.3.1; FWD-12) */
    TEST_ASSERT_EQUAL_HEX8(0x19, out[n - 1U]);
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(SUBACK_OK, sizeof(SUBACK_OK), T0));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_READY, leg.state);
}

static void test_session_present_needs_no_subscribe(void)
{
    open_ready();
    TEST_ASSERT_TRUE(last_session);
    TEST_ASSERT_EQUAL(0, pending_tx());
}

/* --- The broker's limits ---------------------------------------------------- */

static void test_the_brokers_limits_are_kept(void)
{
    /* Receive Maximum 2, Maximum Packet Size 64, Server Keep Alive 3 s,
     * Retain Available 0. */
    static const uint8_t props[] = { 0x21, 0x00, 0x02, 0x27, 0x00, 0x00, 0x00, 0x40, 0x13, 0x00, 0x03, 0x25, 0x00 };
    uint8_t b[32];
    size_t n;
    uint8_t out[sizeof(tx)];
    static uint8_t big[60];
    iotc_leg_msg_t m = down_msg(0, 0);
    uint32_t next = 0;

    n = connack(b, true, props, sizeof(props));
    open_with(b, n);
    TEST_ASSERT_EQUAL_UINT16(2, leg.server.receive_max);
    TEST_ASSERT_EQUAL_UINT32(64, leg.server.max_packet);
    TEST_ASSERT_EQUAL_UINT16(3, leg.server.keep_alive_s);
    TEST_ASSERT_FALSE(leg.server.retain);

    m.retain = true;
    TEST_ASSERT_EQUAL(IOTC_LEG_NO_RETAIN, iotc_leg_publish(&leg, &m, NULL, T0));
    m.retain = false;
    m.payload = big;
    m.payload_len = sizeof(big);
    TEST_ASSERT_EQUAL(IOTC_LEG_TOO_LARGE, iotc_leg_publish(&leg, &m, NULL, T0));
    TEST_ASSERT_EQUAL(0, pending_tx());

    m = down_msg(1, 0);
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, NULL, T0));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, NULL, T0));
    TEST_ASSERT_EQUAL(IOTC_LEG_FULL, iotc_leg_publish(&leg, &m, NULL, T0));   /* the broker's 2, not our 3 */
    (void)take_tx(out, sizeof(out));

    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_tick(&leg, T0 + 3000U, &next));   /* its keep-alive, not our 10 s */
    TEST_ASSERT_EQUAL(2, take_tx(out, sizeof(out)));
    TEST_ASSERT_EQUAL_HEX8(0xC0, out[0]);
}

static void test_a_broker_without_qos_1_is_no_use(void)
{
    static const uint8_t props[] = { 0x24, 0x00 };   /* Maximum QoS 0 */
    uint8_t b[16];
    size_t n;

    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    n = connack(b, true, props, sizeof(props));
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(b, n, T0));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_IDLE, leg.state);
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_LIMITS, leg.why);
    TEST_ASSERT_EQUAL(1, n_session);   /* the session's state still counts */
}

/* Found by fuzz_local_leg: a new session whose SUBSCRIBE the broker can't
 * take still says that down publishes in flight are forgotten. */
static void test_a_new_session_is_reported_even_if_it_ends_at_once(void)
{
    static const uint8_t props[] = { 0x27, 0x00, 0x00, 0x00, 0x08 };   /* Maximum Packet Size 8 */
    iotc_leg_msg_t m = down_msg(1, 0);
    uint8_t b[16];
    size_t n;
    uint8_t out[sizeof(tx)];

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, NULL, T0));
    iotc_leg_close(&leg, IOTC_FWD_LOCAL_WHY_SOCKET);
    n_session = 0;
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    (void)take_tx(out, sizeof(out));
    n = connack(b, false, props, sizeof(props));
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(b, n, T0));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_TOO_LARGE, leg.why);
    TEST_ASSERT_EQUAL(1, n_session);
    TEST_ASSERT_FALSE(last_session);
    TEST_ASSERT_EQUAL_UINT16(0, leg.n_out);
}

/* --- Up: from the broker ------------------------------------------------------ */

static void test_qos1_is_acknowledged_only_when_asked(void)
{
    uint8_t b[64];
    uint8_t out[16];
    size_t n;
    static const uint8_t puback[] = { 0x40, 0x02, 0x00, 0x07 };

    open_ready();
    n = publish(b, 1, 7, "cloud/out/a", "hello", false);
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(b, n, T0));
    TEST_ASSERT_EQUAL(1, n_got);
    TEST_ASSERT_EQUAL_UINT16(7, got[0].packet_id);
    TEST_ASSERT_EQUAL_UINT8(1, got[0].qos);
    TEST_ASSERT_EQUAL_MEMORY("hello", got[0].payload, 5);
    TEST_ASSERT_EQUAL(0, pending_tx());   /* nothing until the cloud has it */
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_ack(&leg, 7, T0));
    TEST_ASSERT_EQUAL(sizeof(puback), take_tx(out, sizeof(out)));
    TEST_ASSERT_EQUAL_MEMORY(puback, out, sizeof(puback));
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_ack(&leg, 7, T0));   /* nothing unacknowledged */
}

static void test_qos0_needs_no_acknowledgement(void)
{
    uint8_t b[64];
    size_t n;

    open_ready();
    n = publish(b, 0, 0, "cloud/out/s", "x", false);
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(b, n, T0));
    TEST_ASSERT_EQUAL(1, n_got);
    TEST_ASSERT_EQUAL_UINT16(0, got[0].packet_id);
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_ack(&leg, 1, T0));
}

static void test_the_retain_flag_comes_as_published(void)
{
    uint8_t b[64];
    size_t n;

    open_ready();
    n = publish(b, 0, 0, "cloud/out/s", "x", false);
    b[0] |= 0x01U;   /* RETAIN */
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(b, n, T0));
    TEST_ASSERT_TRUE(got[0].retain);
}

static void test_bytes_one_at_a_time_and_packets_together(void)
{
    uint8_t b[128];
    size_t n;

    open_ready();
    n = publish(b, 1, 1, "cloud/out/a", "one", false);
    n += publish(&b[n], 1, 2, "cloud/out/b", "two", true);
    for (size_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(&b[i], 1, T0));
    }
    TEST_ASSERT_EQUAL(2, n_got);
    TEST_ASSERT_TRUE(got[1].dup);
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_ack(&leg, 1, T0));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_ack(&leg, 2, T0));
    n_got = 0;
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(b, n, T0));
    TEST_ASSERT_EQUAL(2, n_got);
}

static void test_more_than_receive_maximum_ends_the_connection(void)
{
    uint8_t b[64];
    size_t n;

    open_ready();
    for (uint16_t id = 1; id <= 4U; id++) {
        n = publish(b, 1, id, "cloud/out/a", "x", false);
        TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(b, n, T0));
    }
    n = publish(b, 1, 5, "cloud/out/a", "x", false);
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(b, n, T0));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_IDLE, leg.state);
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_OVERRUN, leg.why);
}

static void test_up_messages_may_come_while_subscribing(void)
{
    uint8_t b[64];
    uint8_t out[sizeof(tx)];
    size_t n;

    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    (void)take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(CONNACK_NEW, sizeof(CONNACK_NEW), T0));
    n = publish(b, 1, 9, "cloud/out/a", "x", false);   /* before SUBACK: MQTT allows it */
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(b, n, T0));
    TEST_ASSERT_EQUAL(1, n_got);
}

/* --- Down: to the broker ------------------------------------------------------ */

static void test_qos0_down_is_sent_as_given(void)
{
    uint8_t out[sizeof(tx)];
    iotc_leg_msg_t m = down_msg(0, 0);
    uint16_t id = 99;
    size_t n;

    open_ready();
    m.retain = true;
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &id, T0));
    TEST_ASSERT_EQUAL_UINT16(0, id);
    n = take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL_HEX8(0x31, out[0]);   /* PUBLISH, QoS 0, RETAIN */
    TEST_ASSERT_EQUAL(2U + 2U + 14U + 1U + 2U, n);
    TEST_ASSERT_EQUAL_MEMORY("cloud/in/valve", &out[4], 14);
    TEST_ASSERT_EQUAL_MEMORY("on", &out[n - 2U], 2);
}

static void test_qos1_down_gets_ids_and_their_pubacks(void)
{
    uint8_t out[sizeof(tx)];
    iotc_leg_msg_t m = down_msg(1, 0);
    uint16_t a = 0;
    uint16_t b = 0;

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &a, T0));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &b, T0));
    TEST_ASSERT_NOT_EQUAL(0, a);
    TEST_ASSERT_NOT_EQUAL(1, a);   /* the SUBSCRIBE's */
    TEST_ASSERT_NOT_EQUAL(a, b);
    (void)take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL_HEX8(0x32, out[0]);   /* PUBLISH, QoS 1 */
    TEST_ASSERT_EQUAL_HEX8(a >> 8, out[2U + 2U + 14U]);
    TEST_ASSERT_EQUAL_HEX8(a & 0xFFU, out[2U + 2U + 14U + 1U]);

    puback_from_broker(b, 0, T0);   /* in any order */
    puback_from_broker(a, 0x87, T0);   /* not authorized */
    TEST_ASSERT_EQUAL(2, n_pubacked);
    TEST_ASSERT_EQUAL_UINT16(b, pubacked[0]);
    TEST_ASSERT_EQUAL_UINT8(0, puback_reason[0]);
    TEST_ASSERT_EQUAL_UINT16(a, pubacked[1]);
    TEST_ASSERT_EQUAL_UINT8(0x87, puback_reason[1]);
    TEST_ASSERT_EQUAL_UINT16(0, leg.n_out);
}

static void test_qos1_down_stops_at_out_max(void)
{
    iotc_leg_msg_t m = down_msg(1, 0);
    uint16_t id = 0;

    open_ready();
    for (unsigned int i = 0; i < OUT_MAX; i++) {
        TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &id, T0));
    }
    TEST_ASSERT_EQUAL(IOTC_LEG_FULL, iotc_leg_publish(&leg, &m, &id, T0));
    m = down_msg(0, 0);
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &id, T0));   /* QoS 0 needs no ID */
    puback_from_broker(leg.cfg.out_ids[0], 0, T0);
    m = down_msg(1, 0);
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &id, T0));
}

static void test_a_full_send_buffer_waits(void)
{
    iotc_leg_msg_t m = down_msg(1, 0);
    uint16_t id = 0;
    unsigned int sent = 0;

    cfg.out_max = 64;
    {
        static uint16_t many[64];
        cfg.out_ids = many;
        TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_init(&leg, &cfg));
    }
    open_ready();
    while (iotc_leg_publish(&leg, &m, &id, T0) == IOTC_LEG_OK) {
        sent++;
    }
    TEST_ASSERT_EQUAL(IOTC_LEG_TX_FULL, iotc_leg_publish(&leg, &m, &id, T0));
    TEST_ASSERT_EQUAL_UINT16(sent, leg.n_out);   /* the refused one took no ID */
    iotc_leg_sent(&leg, 64);
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &id, T0));
}

static void test_a_publish_larger_than_the_send_buffer_is_refused(void)
{
    static uint8_t big[sizeof(tx)];
    iotc_leg_msg_t m = down_msg(0, 0);

    open_ready();
    m.payload = big;
    m.payload_len = sizeof(tx) - IOTC_LEG_TX_SPARE;   /* with its header, more than room for it */
    TEST_ASSERT_EQUAL(IOTC_LEG_TOO_LARGE, iotc_leg_publish(&leg, &m, NULL, T0));
}

static void test_qos1_down_goes_again_after_a_kept_session(void)
{
    uint8_t out[sizeof(tx)];
    iotc_leg_msg_t m = down_msg(1, 0);
    uint16_t a = 0;
    uint16_t b = 0;
    uint16_t id = 0;

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &a, T0));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &b, T0));
    iotc_leg_close(&leg, IOTC_FWD_LOCAL_WHY_SOCKET);
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_publish(&leg, &m, &id, T0));   /* not connected */

    open_ready();
    TEST_ASSERT_TRUE(last_session);
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_publish(&leg, &m, &id, T0));   /* the old ones first */
    m.packet_id = b;
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_publish(&leg, &m, &id, T0));   /* in their order */
    m.packet_id = a;
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &id, T0));
    TEST_ASSERT_EQUAL_UINT16(a, id);
    (void)take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL_HEX8(0x3A, out[0]);   /* PUBLISH, QoS 1, DUP */
    m.packet_id = b;
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &id, T0));
    m.packet_id = 0;
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &id, T0));   /* now new ones */
    TEST_ASSERT_NOT_EQUAL(a, id);
    TEST_ASSERT_NOT_EQUAL(b, id);
    puback_from_broker(a, 0, T0);
    TEST_ASSERT_EQUAL(1, n_pubacked);
}

static void test_qos1_down_is_forgotten_with_the_session(void)
{
    uint8_t out[sizeof(tx)];
    iotc_leg_msg_t m = down_msg(1, 0);
    uint16_t a = 0;
    uint16_t id = 0;

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &a, T0));
    iotc_leg_close(&leg, IOTC_FWD_LOCAL_WHY_SOCKET);
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    (void)take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(CONNACK_NEW, sizeof(CONNACK_NEW), T0));
    TEST_ASSERT_FALSE(last_session);
    TEST_ASSERT_EQUAL_UINT16(0, leg.n_out);
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(SUBACK_OK, sizeof(SUBACK_OK), T0));
    m.packet_id = a;
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_publish(&leg, &m, &id, T0));   /* its ID is gone */
    m.packet_id = 0;
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &id, T0));   /* as a new one */
}

static void test_a_puback_for_nothing_in_flight_is_a_protocol_error(void)
{
    static const uint8_t puback[] = { 0x40, 0x02, 0x00, 0x05 };

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(puback, sizeof(puback), T0));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_PROTOCOL, leg.why);
}

static void test_a_puback_for_one_not_yet_sent_again_is_a_protocol_error(void)
{
    iotc_leg_msg_t m = down_msg(1, 0);
    uint16_t a = 0;
    uint8_t b[8];

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, &a, T0));
    iotc_leg_close(&leg, IOTC_FWD_LOCAL_WHY_SOCKET);
    open_ready();
    b[0] = 0x40;
    b[1] = 0x02;
    b[2] = (uint8_t)(a >> 8);
    b[3] = (uint8_t)a;
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(b, 4, T0));
}

static void test_down_publishes_are_checked(void)
{
    iotc_leg_msg_t m = down_msg(2, 0);

    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_publish(&leg, &m, NULL, T0));   /* not connected */
    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_publish(&leg, &m, NULL, T0));   /* QoS 2 */
    m = down_msg(0, 5);
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_publish(&leg, &m, NULL, T0));   /* QoS 0 with an ID */
    m = down_msg(0, 0);
    m.topic_len = 0;
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_publish(&leg, &m, NULL, T0));
    m = down_msg(1, 77);
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_publish(&leg, &m, NULL, T0));   /* never in flight */
}

/* --- What ends the connection ---------------------------------------------------- */

static void test_refusals(void)
{
    static const uint8_t refused[] = { 0x20, 0x03, 0x00, 0x87, 0x00 };
    static const uint8_t suback_failed[] = { 0x90, 0x04, 0x00, 0x01, 0x00, 0x80 };
    uint8_t out[sizeof(tx)];

    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(refused, sizeof(refused), T0));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_IDLE, leg.state);
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_REFUSED, leg.why);

    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    (void)take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(CONNACK_NEW, sizeof(CONNACK_NEW), T0));
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(suback_failed, sizeof(suback_failed), T0));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_REFUSED, leg.why);
}

static void test_out_of_order_and_unknown_packets(void)
{
    uint8_t b[64];
    uint8_t out[sizeof(tx)];
    size_t n = publish(b, 1, 1, "cloud/out/a", "x", false);
    static const uint8_t suback_wrong_id[] = { 0x90, 0x04, 0x00, 0x02, 0x00, 0x01 };
    static const uint8_t connect[] = { 0x10, 0x00 };
    static const uint8_t puback[] = { 0x40, 0x02, 0x00, 0x02 };

    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(b, n, T0));   /* PUBLISH before CONNACK */
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_PROTOCOL, leg.why);

    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    (void)take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(CONNACK_NEW, sizeof(CONNACK_NEW), T0));
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(suback_wrong_id, sizeof(suback_wrong_id), T0));

    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    (void)take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(CONNACK_NEW, sizeof(CONNACK_NEW), T0));
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(puback, sizeof(puback), T0));   /* PUBACK while subscribing */

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(CONNACK_NEW, sizeof(CONNACK_NEW), T0));   /* a second CONNACK */
    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(connect, sizeof(connect), T0));
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, feed(connect, sizeof(connect), T0));   /* closed: nothing to receive */
}

static void test_qos2_is_a_protocol_error(void)
{
    uint8_t b[64];
    size_t n;

    open_ready();
    n = publish(b, 2, 1, "cloud/out/a", "x", false);
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(b, n, T0));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_PROTOCOL, leg.why);
}

static void test_larger_than_the_buffer(void)
{
    /* PUBLISH announcing 2^21 bytes: larger than our Maximum Packet Size. */
    static const uint8_t huge[] = { 0x30, 0x80, 0x80, 0x80, 0x01 };

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(huge, sizeof(huge), T0));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_TOO_LARGE, leg.why);
}

static void test_bad_remaining_length(void)
{
    static const uint8_t bad[] = { 0x30, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F };

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(bad, sizeof(bad), T0));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_PROTOCOL, leg.why);
}

static void test_keep_alive(void)
{
    static const uint8_t pingresp[] = { 0xD0, 0x00 };
    uint8_t out[8];
    uint32_t next = 0;

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_tick(&leg, T0 + 5000U, &next));
    TEST_ASSERT_EQUAL_UINT32(T0 + 10000U, next);
    TEST_ASSERT_EQUAL(0, pending_tx());
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_tick(&leg, T0 + 10000U, &next));
    TEST_ASSERT_EQUAL(2, take_tx(out, sizeof(out)));
    TEST_ASSERT_EQUAL_HEX8(0xC0, out[0]);
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(pingresp, sizeof(pingresp), T0 + 10010U));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_tick(&leg, T0 + 20000U, &next));   /* the next PINGREQ */
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, iotc_leg_tick(&leg, T0 + 30000U, &next));   /* no PINGRESP */
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_IDLE, leg.state);
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_TIMEOUT, leg.why);
}

/* As the client's connection to the cloud: the broker may ask for more
 * pings, never for fewer. */
static void test_a_brokers_longer_keep_alive_or_none_doesnt_delay_ours(void)
{
    static const uint8_t longer[] = { 0x13, 0xFF, 0xFF };
    static const uint8_t none[] = { 0x13, 0x00, 0x00 };
    static const uint8_t *const props[] = { longer, none };

    for (int i = 0; i < 2; i++) {
        uint8_t b[16];
        uint8_t out[sizeof(tx)];
        uint32_t next = 0;
        uint32_t ours;
        size_t n;

        setUp();
        ours = (uint32_t)leg.cfg.keep_alive_s * 1000U;
        TEST_ASSERT_NOT_EQUAL(0, ours);
        n = connack(b, true, props[i], 3);
        open_with(b, n);
        TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_tick(&leg, T0 + ours, &next));
        TEST_ASSERT_EQUAL(2, take_tx(out, sizeof(out)));
        TEST_ASSERT_EQUAL_HEX8(0xC0, out[0]);   /* PINGREQ */
        TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, iotc_leg_tick(&leg, T0 + 2U * ours, &next));   /* no PINGRESP */
        TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_TIMEOUT, leg.why);
    }
}

static void test_connack_and_suback_timeouts(void)
{
    uint8_t out[sizeof(tx)];
    uint32_t next = 0;

    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_tick(&leg, T0 + 100U, &next));
    TEST_ASSERT_EQUAL_UINT32(T0 + IOTC_LEG_CONNECT_TIMEOUT_MS, next);
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, iotc_leg_tick(&leg, T0 + IOTC_LEG_CONNECT_TIMEOUT_MS, &next));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_TIMEOUT, leg.why);

    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_open(&leg, T0));
    (void)take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(CONNACK_NEW, sizeof(CONNACK_NEW), T0 + 1000U));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_tick(&leg, T0 + 1000U + IOTC_LEG_CONNECT_TIMEOUT_MS - 1U, &next));
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, iotc_leg_tick(&leg, T0 + 1000U + IOTC_LEG_CONNECT_TIMEOUT_MS, &next));
}

static void test_server_disconnect_and_ours(void)
{
    static const uint8_t disconnect[] = { 0xE0, 0x00 };
    uint8_t out[8];

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_disconnect(&leg));
    TEST_ASSERT_EQUAL(4, take_tx(out, sizeof(out)));   /* reason 0, no properties */
    TEST_ASSERT_EQUAL_HEX8(0xE0, out[0]);
    TEST_ASSERT_EQUAL_HEX8(0x00, out[2]);
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(disconnect, sizeof(disconnect), T0));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_SERVER, leg.why);
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_disconnect(&leg));
}

static void test_close_forgets_the_unacknowledged(void)
{
    uint8_t b[64];
    size_t n;

    open_ready();
    n = publish(b, 1, 3, "cloud/out/a", "x", false);
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(b, n, T0));
    iotc_leg_close(&leg, IOTC_FWD_LOCAL_WHY_CLOSED);
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_ack(&leg, 3, T0));
    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_ack(&leg, 3, T0));   /* the broker sends it again */
}

/* --- A full send buffer, and the broker's oddities ---------------------------------- */

/* Fill the send buffer exactly, with QoS 0 publishes nobody takes. */
static void fill_tx(void)
{
    static uint8_t body[109];
    iotc_leg_msg_t m = down_msg(0, 0);
    size_t room = sizeof(tx) - pending_tx();

    m.payload = body;
    while (room > 0U) {
        /* A QoS 0 publish to cloud/in/valve is its payload and 19 bytes;
         * the leg takes 128 at most here (sizeof(tx) - IOTC_LEG_TX_SPARE). */
        size_t packet = room >= 147U ? 128U : room > 128U ? room / 2U : room;

        TEST_ASSERT_TRUE(packet >= 19U);
        m.payload_len = packet - 19U;
        TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, NULL, T0));
        room -= packet;
    }
    TEST_ASSERT_EQUAL(sizeof(tx), pending_tx());
}

static void test_a_full_send_buffer_holds_the_puback_the_ping_and_the_disconnect(void)
{
    uint8_t b[64];
    size_t n = publish(b, 1, 5, "t/1", "x", false);
    uint32_t next = 0;

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(b, n, T0));
    fill_tx();
    TEST_ASSERT_EQUAL(IOTC_LEG_TX_FULL, iotc_leg_ack(&leg, 5, T0));
    TEST_ASSERT_EQUAL(IOTC_LEG_TX_FULL, iotc_leg_tick(&leg, T0 + 10000U, &next));
    TEST_ASSERT_EQUAL_UINT32(T0 + 10000U, next);   /* as soon as there is room */
    TEST_ASSERT_EQUAL(IOTC_LEG_TX_FULL, iotc_leg_disconnect(&leg));

    iotc_leg_sent(&leg, sizeof(tx) + 100U);   /* more than it had: all of it */
    TEST_ASSERT_EQUAL(0, pending_tx());
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_ack(&leg, 5, T0 + 10000U));
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_tick(&leg, T0 + 10000U, &next));
    TEST_ASSERT_EQUAL(4U, pending_tx());   /* the PUBACK, which restarts the keep-alive */
    TEST_ASSERT_EQUAL_UINT32(T0 + 20000U, next);
}

static void test_credentials_too_long_for_the_send_buffer_are_refused(void)
{
    static char name[sizeof(tx)];   /* the whole send buffer */

    memset(name, 'u', sizeof(name) - 1U);
    cfg.username = name;
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_init(&leg, &cfg));
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_open(&leg, T0));
    TEST_ASSERT_EQUAL(0, pending_tx());
}

static void test_a_pingresp_with_a_body_is_a_protocol_error(void)
{
    static const uint8_t b[] = { 0xD0, 0x01, 0x00 };

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_ENDED, feed(b, sizeof(b), T0));
    TEST_ASSERT_EQUAL(IOTC_FWD_LOCAL_WHY_PROTOCOL, leg.why);
}

/* --- Properties (FWD-13) ---------------------------------------------------- */

static void test_up_properties_are_read_and_others_skipped(void)
{
    /* A PUBLISH, QoS 0: topic "t/1", a user property, the payload format,
     * a message expiry of 300 s, a content type, then the payload "x". */
    static const uint8_t b[] = { 0x30, 34,  0,   3,   't', '/', '1', 27,  0x26, 0,   1,   'k', 0,   1,   'v', 0x01, 1,
                                 0x02, 0,   0,   1,   0x2C, 0x03, 0,  10,  't', 'e', 'x', 't', '/', 'p', 'l', 'a', 'i',
                                 'n',  'x' };

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(b, sizeof(b), T0));
    TEST_ASSERT_EQUAL(1, n_got);
    TEST_ASSERT_TRUE(got_has_props[0]);
    TEST_ASSERT_EQUAL_UINT8(1, got_props[0].payload_format);
    TEST_ASSERT_EQUAL_UINT32(300, got_props[0].expiry_s);
    TEST_ASSERT_EQUAL_UINT16(10, got_props[0].content_type_len);
    TEST_ASSERT_EQUAL_STRING("text/plain", got_props[0].content_type);
    TEST_ASSERT_EQUAL_MEMORY("x", got_payload[0], 1);
}

static void test_up_without_properties_gives_none(void)
{
    uint8_t b[64];
    size_t n = publish(b, 0, 0, "t/1", "x", false);

    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, feed(b, n, T0));
    TEST_ASSERT_EQUAL(1, n_got);
    TEST_ASSERT_FALSE(got_has_props[0]);
}

static void test_down_properties_are_sent_as_given(void)
{
    static const uint8_t want[] = { 14, 0x01, 1, 0x02, 0, 0, 0, 30, 0x03, 0, 4, 't', 'e', 'x', 't' };
    uint8_t out[sizeof(tx)];
    iotc_leg_msg_t m = down_msg(0, 0);
    iotc_props_t props;
    size_t n;

    memset(&props, 0, sizeof(props));
    props.content_type = "text";
    props.content_type_len = 4;
    props.payload_format = 1;
    props.expiry_s = 30;
    m.props = &props;
    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_OK, iotc_leg_publish(&leg, &m, NULL, T0));
    n = take_tx(out, sizeof(out));
    TEST_ASSERT_EQUAL(2U + 2U + 14U + sizeof(want) + 2U, n);
    TEST_ASSERT_EQUAL_MEMORY(want, &out[2U + 2U + 14U], sizeof(want));
    TEST_ASSERT_EQUAL_MEMORY("on", &out[n - 2U], 2);
}

static void test_down_properties_mqtt_hasnt_are_refused(void)
{
    char long_type[IOTC_CONTENT_TYPE_MAX + 1];
    iotc_leg_msg_t m = down_msg(0, 0);
    iotc_props_t props;

    memset(long_type, 'a', sizeof(long_type));
    memset(&props, 0, sizeof(props));
    props.payload_format = 2;
    m.props = &props;
    open_ready();
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_publish(&leg, &m, NULL, T0));
    props.payload_format = 0;
    props.content_type = long_type;
    props.content_type_len = sizeof(long_type);
    TEST_ASSERT_EQUAL(IOTC_LEG_ARG, iotc_leg_publish(&leg, &m, NULL, T0));
    TEST_ASSERT_EQUAL(0, pending_tx());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_configuration_that_cant_work_is_refused);
    RUN_TEST(test_connect_resumes_with_the_window_and_the_buffer_as_limits);
    RUN_TEST(test_connect_carries_the_credentials);
    RUN_TEST(test_no_session_subscribes_then_session);
    RUN_TEST(test_session_present_needs_no_subscribe);
    RUN_TEST(test_the_brokers_limits_are_kept);
    RUN_TEST(test_a_broker_without_qos_1_is_no_use);
    RUN_TEST(test_a_new_session_is_reported_even_if_it_ends_at_once);
    RUN_TEST(test_qos1_is_acknowledged_only_when_asked);
    RUN_TEST(test_qos0_needs_no_acknowledgement);
    RUN_TEST(test_the_retain_flag_comes_as_published);
    RUN_TEST(test_bytes_one_at_a_time_and_packets_together);
    RUN_TEST(test_more_than_receive_maximum_ends_the_connection);
    RUN_TEST(test_up_messages_may_come_while_subscribing);
    RUN_TEST(test_qos0_down_is_sent_as_given);
    RUN_TEST(test_qos1_down_gets_ids_and_their_pubacks);
    RUN_TEST(test_qos1_down_stops_at_out_max);
    RUN_TEST(test_a_full_send_buffer_waits);
    RUN_TEST(test_a_publish_larger_than_the_send_buffer_is_refused);
    RUN_TEST(test_qos1_down_goes_again_after_a_kept_session);
    RUN_TEST(test_qos1_down_is_forgotten_with_the_session);
    RUN_TEST(test_a_puback_for_nothing_in_flight_is_a_protocol_error);
    RUN_TEST(test_a_puback_for_one_not_yet_sent_again_is_a_protocol_error);
    RUN_TEST(test_down_publishes_are_checked);
    RUN_TEST(test_refusals);
    RUN_TEST(test_out_of_order_and_unknown_packets);
    RUN_TEST(test_qos2_is_a_protocol_error);
    RUN_TEST(test_larger_than_the_buffer);
    RUN_TEST(test_bad_remaining_length);
    RUN_TEST(test_a_full_send_buffer_holds_the_puback_the_ping_and_the_disconnect);
    RUN_TEST(test_credentials_too_long_for_the_send_buffer_are_refused);
    RUN_TEST(test_a_pingresp_with_a_body_is_a_protocol_error);
    RUN_TEST(test_up_properties_are_read_and_others_skipped);
    RUN_TEST(test_up_without_properties_gives_none);
    RUN_TEST(test_down_properties_are_sent_as_given);
    RUN_TEST(test_down_properties_mqtt_hasnt_are_refused);
    RUN_TEST(test_keep_alive);
    RUN_TEST(test_a_brokers_longer_keep_alive_or_none_doesnt_delay_ours);
    RUN_TEST(test_connack_and_suback_timeouts);
    RUN_TEST(test_server_disconnect_and_ours);
    RUN_TEST(test_close_forgets_the_unacknowledged);
    return UNITY_END();
}
