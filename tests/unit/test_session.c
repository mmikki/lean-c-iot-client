/* Connected (api-design.md, section 12, step 3b): the command queue,
 * publishing at QoS 0 and 1 with result events, subscribing and
 * unsubscribing, keep-alive, messages too large for the buffer, and
 * bounded steps (API-2, API-4, MQTT-3 to MQTT-5, MQTT-8, CONN-2, CONN-4,
 * EVT-3). */
#include <string.h>

#include "core.h"
#include "fake_broker.h"
#include "fake_pal.h"
#include "iotc_time.h"
#include "transport.h"
#include "unity.h"

#define MAX_EVENTS 64
#define MAX_RX 16

static uint32_t start_ms = 1000U;   /* the wrap tests move it */
static iotc_pal_t pal;
static iotc_t client;
static iotc_config_t cfg;
static iotc_event_t events[MAX_EVENTS];
static unsigned int n_events;
static size_t sent_pos;             /* how far the tests have read what the client sent */

/* Received messages, copied. */
static struct {
    void *ctx;
    char topic[64];
    char payload[64];
    uint8_t qos;
} rx[MAX_RX];
static unsigned int n_rx;

/* Publishes again from the event callback, for the bounded step test. */
static bool republish;

static const uint8_t payload[] = "{\"t\":21.5}";
static iotc_msg_t msg;

static void on_message(void *ctx, const iotc_rx_msg_t *m)
{
    if (n_rx < MAX_RX) {
        size_t t = m->topic_len < sizeof(rx[0].topic) - 1U ? m->topic_len : sizeof(rx[0].topic) - 1U;
        size_t p = m->payload_len < sizeof(rx[0].payload) - 1U ? m->payload_len : sizeof(rx[0].payload) - 1U;
        rx[n_rx].ctx = ctx;
        memcpy(rx[n_rx].topic, m->topic, t);
        rx[n_rx].topic[t] = '\0';
        memcpy(rx[n_rx].payload, m->payload, p);
        rx[n_rx].payload[p] = '\0';
        rx[n_rx].qos = m->qos;
        n_rx++;
    }
}

static void on_event(void *ctx, const iotc_event_t *e)
{
    (void)ctx;
    if (n_events < MAX_EVENTS) {
        events[n_events++] = *e;
    }
    if (republish && e->type == IOTC_EV_PUBLISHED) {
        (void)iotc_publish(&client, &msg, NULL);
    }
}

void setUp(void)
{
    fake_pal_init(&pal);
    pal.now_ms = start_ms;
    pal.resolved.family = 4;
    memset(&cfg, 0, sizeof(cfg));
    cfg.host = "broker.test";
    cfg.port = 8883;
    cfg.client_id = "SX100-000300";
    cfg.keep_alive_s = 60;
    cfg.clean_session = true;
    cfg.backoff.base_ms = 1000;
    cfg.backoff.max_ms = 8000;
    cfg.on_event = on_event;
    n_events = 0;
    n_rx = 0;
    republish = false;
    memset(&msg, 0, sizeof(msg));
    msg.topic = "d2c/SX100-000300/telemetry";
    msg.topic_len = (uint16_t)strlen(msg.topic);
    msg.payload = payload;
    msg.payload_len = sizeof(payload) - 1U;
}

void tearDown(void)
{
    start_ms = 1000U;   /* if a wrap test failed half-way */
}

static uint32_t step(void)
{
    uint32_t next = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_step(&client, pal.now_ms, &next));
    return next;
}

static uint32_t settle(void)
{
    for (int i = 0; i < 50; i++) {
        uint32_t next = step();
        if (next != pal.now_ms) {
            return next;
        }
    }
    TEST_FAIL_MESSAGE("the client never settles");
    return 0;
}

/* Connected, with the CONNECT read and the events cleared. */
static void connect_with(void (*connack)(void))
{
    fake_packet_t k;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    pal.resolve_result = 0;
    pal.connect_result = 0;
    (void)settle();
    connack();
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    sent_pos = 0;
    TEST_ASSERT_TRUE(fake_broker_next(&pal, &sent_pos, &k));   /* CONNECT */
    n_events = 0;
}

static void plain_connack(void)
{
    fake_broker_connack(&pal, false, FAKE_RC_SUCCESS, 0);
}

static void connected(void)
{
    connect_with(plain_connack);
}

/* The next packet the client sent; fails the test if there is none. */
static fake_packet_t sent(void)
{
    fake_packet_t k;
    memset(&k, 0, sizeof(k));
    TEST_ASSERT_TRUE_MESSAGE(fake_broker_next(&pal, &sent_pos, &k), "nothing more was sent");
    return k;
}

static bool nothing_more_sent(void)
{
    return sent_pos == pal.tx_len;
}

static fake_publish_t sent_publish(void)
{
    fake_packet_t k = sent();
    fake_publish_t p;
    TEST_ASSERT_TRUE(fake_broker_parse_publish(&k, &p));
    return p;
}

static uint16_t sent_sub(uint8_t type, const char *filter)
{
    fake_packet_t k = sent();
    uint16_t packet_id = 0;
    char f[128];
    uint8_t options;
    TEST_ASSERT_EQUAL_HEX8(type, k.type);
    TEST_ASSERT_TRUE(fake_broker_parse_sub(&k, &packet_id, f, sizeof(f), &options));
    TEST_ASSERT_EQUAL_STRING(filter, f);
    return packet_id;
}

static const iotc_event_t *last_event(iotc_event_type_t type)
{
    for (unsigned int i = n_events; i > 0U; i--) {
        if (events[i - 1U].type == type) {
            return &events[i - 1U];
        }
    }
    TEST_FAIL_MESSAGE("no such event");
    return NULL;
}

static unsigned int count_events(iotc_event_type_t type)
{
    unsigned int n = 0;
    for (unsigned int i = 0; i < n_events; i++) {
        n += events[i].type == type ? 1U : 0U;
    }
    return n;
}

static iotc_sub_t sub_on(const char *filter, uint8_t qos)
{
    iotc_sub_t s;
    memset(&s, 0, sizeof(s));
    s.filter = filter;
    s.qos = qos;
    s.on_message = on_message;
    return s;
}

/* Subscribed, with SUBACK granting qos. */
static void subscribed(iotc_sub_t *s)
{
    uint16_t packet_id;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, s));
    (void)settle();
    packet_id = sent_sub(0x80, s->filter);
    fake_broker_suback(&pal, packet_id, s->qos, NULL);
    (void)settle();
    TEST_ASSERT_TRUE(last_event(IOTC_EV_SUBSCRIBED)->u.subscription.ok);
}

/* --- Publishing (MQTT-3, API-4) ---------------------------------------------- */

static void test_a_qos0_publish_is_sent_and_reported_sent(void)
{
    uint32_t id = 0;
    fake_publish_t p;
    iotc_stats_t stats;

    connected();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, &id));
    TEST_ASSERT_EQUAL_UINT32(1, id);
    TEST_ASSERT_EQUAL_UINT(1, pal.wakes - 1U);   /* iotc_connect() woke it once before */
    TEST_ASSERT_TRUE(nothing_more_sent());       /* queued: the loop sends it */
    (void)settle();

    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING("d2c/SX100-000300/telemetry", p.topic);
    TEST_ASSERT_EQUAL_UINT8(0, p.qos);
    TEST_ASSERT_FALSE(p.retain);
    TEST_ASSERT_EQUAL_UINT(msg.payload_len, p.payload_len);
    TEST_ASSERT_EQUAL_MEMORY(payload, p.payload, p.payload_len);
    TEST_ASSERT_EQUAL_UINT32(1, last_event(IOTC_EV_PUBLISHED)->u.published.id);
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_SENT, last_event(IOTC_EV_PUBLISHED)->u.published.result);
    iotc_stats(&client, &stats);
    TEST_ASSERT_EQUAL_UINT32(1, stats.published);
}

static void test_a_qos1_publish_is_acknowledged_by_its_puback(void)
{
    uint32_t id = 0;
    fake_publish_t p;

    connected();
    msg.qos = 1;
    msg.retain = true;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, &id));
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_EQUAL_UINT8(1, p.qos);
    TEST_ASSERT_TRUE(p.retain);
    TEST_ASSERT_NOT_EQUAL(0, p.packet_id);
    TEST_ASSERT_EQUAL_UINT(0, count_events(IOTC_EV_PUBLISHED));   /* not before PUBACK */

    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(id, last_event(IOTC_EV_PUBLISHED)->u.published.id);
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_ACKNOWLEDGED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
}

static void test_a_refused_publish_reports_the_servers_code_and_reason(void)
{
    const iotc_event_t *e;
    fake_publish_t p;

    connected();
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    p = sent_publish();
    fake_broker_puback(&pal, p.packet_id, 0x87, "not allowed");
    (void)settle();

    e = last_event(IOTC_EV_PUBLISHED);
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_REFUSED, e->u.published.result);
    TEST_ASSERT_EQUAL_UINT8(0x87, e->u.published.server.code);
    TEST_ASSERT_EQUAL_UINT16(11, e->u.published.server.string_len);
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));   /* the refused delay comes in 3c */
}

static void test_publish_ids_count_up_per_call(void)
{
    uint32_t a = 0;
    uint32_t b = 0;

    connected();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, &a));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, &b));
    TEST_ASSERT_EQUAL_UINT32(a + 1U, b);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(a, events[0].u.published.id);   /* in order */
    TEST_ASSERT_EQUAL_UINT32(b, events[1].u.published.id);
}

static void test_publish_checks_its_arguments_at_once(void)
{
    iotc_msg_t m;
    static uint8_t big[IOTC_TX_QUEUE];

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_publish(&client, &msg, NULL));   /* not connected */
    connected();
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_publish(NULL, &msg, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_publish(&client, NULL, NULL));
    m = msg;
    m.qos = 2;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_publish(&client, &m, NULL));
    m = msg;
    m.topic = "d2c/+/telemetry";
    m.topic_len = (uint16_t)strlen(m.topic);
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_publish(&client, &m, NULL));
    m = msg;
    m.topic_len = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_publish(&client, &m, NULL));
    m = msg;
    m.topic_len = IOTC_TOPIC_MAX + 1U;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_publish(&client, &m, NULL));
    m = msg;
    m.payload = NULL;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_publish(&client, &m, NULL));
    m.payload_len = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &m, NULL));   /* an empty payload */
    m = msg;
    m.payload = big;
    m.payload_len = sizeof(big);
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_publish(&client, &m, NULL));
}

static void max_packet_512(void)
{
    fake_broker_connack(&pal, false, FAKE_RC_SUCCESS, 512);
}

static void test_a_publish_larger_than_the_servers_limit_fails_at_once(void)
{
    static uint8_t big[600];
    iotc_msg_t m = msg;

    connect_with(max_packet_512);
    m.payload = big;
    m.payload_len = sizeof(big);
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_publish(&client, &m, NULL));
    m.payload_len = 400;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &m, NULL));
}

/* --- The queue and the slots: full fails at once (API-2, MQTT-5) ------------- */

static void test_a_full_queue_fails_at_once(void)
{
    connected();
    for (int i = 0; i < IOTC_COMMAND_QUEUE_LEN; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    }
    TEST_ASSERT_EQUAL_INT(IOTC_E_FULL, iotc_publish(&client, &msg, NULL));
    TEST_ASSERT_EQUAL_UINT(0, pal.locks);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(IOTC_COMMAND_QUEUE_LEN, count_events(IOTC_EV_PUBLISHED));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
}

static void test_qos1_publishes_beyond_the_slots_fail_at_once(void)
{
    fake_publish_t first;

    connected();
    msg.qos = 1;
    for (int i = 0; i < IOTC_QOS1_SLOTS; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    }
    TEST_ASSERT_EQUAL_INT(IOTC_E_FULL, iotc_publish(&client, &msg, NULL));
    msg.qos = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));   /* QoS 0 needs no slot */
    (void)settle();

    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_E_FULL, iotc_publish(&client, &msg, NULL));   /* still unacknowledged */
    first = sent_publish();
    fake_broker_puback(&pal, first.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
}

static void receive_max_1(void)
{
    fake_broker_connack_receive_max(&pal, 1);
}

static void test_the_servers_receive_maximum_holds_publishes_back(void)
{
    fake_publish_t p;

    connect_with(receive_max_1);
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_TRUE(nothing_more_sent());   /* the second waits */
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_EQUAL_UINT8(1, p.qos);
}

static void test_a_publish_waits_for_room_to_send(void)
{
    static uint8_t big[1500];
    iotc_msg_t m = msg;

    connected();
    m.payload = big;
    m.payload_len = sizeof(big);
    pal.send_blocked = true;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &m, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &m, NULL));
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(1, count_events(IOTC_EV_PUBLISHED));   /* the second doesn't fit yet */
    TEST_ASSERT_EQUAL_UINT(IOTC_WAIT_READ | IOTC_WAIT_WRITE, iotc_wait_for(&client));

    pal.send_blocked = false;
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(2, count_events(IOTC_EV_PUBLISHED));
    TEST_ASSERT_EQUAL_UINT(sizeof(big), sent_publish().payload_len);
    TEST_ASSERT_EQUAL_UINT(sizeof(big), sent_publish().payload_len);
}

/* --- Subscribing (MQTT-4) ---------------------------------------------------- */

static void test_a_subscription_receives_its_messages(void)
{
    iotc_sub_t s = sub_on("c2d/SX100-000300/#", 1);
    uint8_t options = 0;
    uint16_t packet_id = 0;
    char filter[64];
    fake_packet_t k;
    const iotc_event_t *e;

    connected();
    s.ctx = &s;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &s));
    (void)settle();
    k = sent();
    TEST_ASSERT_TRUE(fake_broker_parse_sub(&k, &packet_id, filter, sizeof(filter), &options));
    TEST_ASSERT_EQUAL_HEX8(0x80, k.type);
    TEST_ASSERT_EQUAL_STRING("c2d/SX100-000300/#", filter);
    TEST_ASSERT_EQUAL_UINT8(1, options & 3U);   /* QoS 1 */
    fake_broker_suback(&pal, packet_id, 1, NULL);
    (void)settle();
    e = last_event(IOTC_EV_SUBSCRIBED);
    TEST_ASSERT_EQUAL_PTR(&s, e->u.subscription.sub);
    TEST_ASSERT_TRUE(e->u.subscription.ok);
    TEST_ASSERT_EQUAL_UINT8(1, e->u.subscription.granted_qos);

    fake_broker_publish(&pal, "c2d/SX100-000300/config/debug", "{\"v\":1}", 7, 1, 42);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(1, n_rx);
    TEST_ASSERT_EQUAL_PTR(&s, rx[0].ctx);
    TEST_ASSERT_EQUAL_STRING("c2d/SX100-000300/config/debug", rx[0].topic);
    TEST_ASSERT_EQUAL_STRING("{\"v\":1}", rx[0].payload);
    TEST_ASSERT_EQUAL_UINT8(1, rx[0].qos);
    k = sent();   /* coreMQTT's PUBACK */
    TEST_ASSERT_TRUE(fake_broker_parse_puback(&k, &packet_id));
    TEST_ASSERT_EQUAL_UINT16(42, packet_id);
}

static void test_a_message_goes_to_the_first_matching_subscription_only(void)
{
    iotc_sub_t first = sub_on("c2d/+/config/#", 0);
    iotc_sub_t second = sub_on("c2d/#", 0);
    iotc_stats_t stats;

    connected();
    first.ctx = &first;
    second.ctx = &second;
    subscribed(&first);
    subscribed(&second);
    fake_broker_publish(&pal, "c2d/SX100-000300/config/mqtt", "{}", 2, 0, 0);
    fake_broker_publish(&pal, "c2d/SX100-000300/other", "{}", 2, 0, 0);
    fake_broker_publish(&pal, "x/unmatched", "{}", 2, 0, 0);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(2, n_rx);
    TEST_ASSERT_EQUAL_PTR(&first, rx[0].ctx);
    TEST_ASSERT_EQUAL_PTR(&second, rx[1].ctx);
    TEST_ASSERT_TRUE(fake_pal_find_log(&pal, "mqtt.unmatched") >= 0);
    iotc_stats(&client, &stats);
    TEST_ASSERT_EQUAL_UINT32(3, stats.received);
}

static void test_a_refused_subscription_is_reported_and_forgotten(void)
{
    iotc_sub_t s = sub_on("c2d/OTHER/#", 1);
    const iotc_event_t *e;
    uint16_t packet_id;

    connected();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &s));
    (void)settle();
    packet_id = sent_sub(0x80, "c2d/OTHER/#");
    fake_broker_suback(&pal, packet_id, 0x87, "not authorized");
    (void)settle();

    e = last_event(IOTC_EV_SUBSCRIBED);
    TEST_ASSERT_FALSE(e->u.subscription.ok);
    TEST_ASSERT_EQUAL_UINT8(0x87, e->u.subscription.server.code);
    TEST_ASSERT_EQUAL_UINT16(14, e->u.subscription.server.string_len);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &s));   /* not subscribed: may try again */
}

static void test_unsubscribing_stops_the_messages(void)
{
    iotc_sub_t s = sub_on("c2d/SX100-000300/#", 0);
    uint16_t packet_id;

    connected();
    subscribed(&s);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_unsubscribe(&client, &s));
    (void)settle();
    packet_id = sent_sub(0xA0, "c2d/SX100-000300/#");
    fake_broker_unsuback(&pal, packet_id, 0);
    (void)settle();
    TEST_ASSERT_TRUE(last_event(IOTC_EV_UNSUBSCRIBED)->u.subscription.ok);
    TEST_ASSERT_EQUAL_PTR(&s, last_event(IOTC_EV_UNSUBSCRIBED)->u.subscription.sub);

    fake_broker_publish(&pal, "c2d/SX100-000300/x", "{}", 2, 0, 0);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(0, n_rx);
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_unsubscribe(&client, &s));   /* not subscribed */
}

static void test_subscribe_checks_its_arguments_at_once(void)
{
    static const char *const bad[] = { "", "a/#/b", "a#", "a+/b", "a/b+", "#/a" };
    static const char *const good[] = { "#", "+", "a/+/b", "a/#", "+/+/#", "/" };
    iotc_sub_t s = sub_on("c2d/#", 0);

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_subscribe(&client, &s));   /* not connected */
    connected();
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        iotc_sub_t b = sub_on(bad[i], 0);
        TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_E_ARG, iotc_subscribe(&client, &b), bad[i]);
    }
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        TEST_ASSERT_TRUE_MESSAGE(iotc_topic_filter_ok(good[i], strlen(good[i])), good[i]);
    }
    s.qos = 2;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_subscribe(&client, &s));
    s.qos = 0;
    s.on_message = NULL;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_subscribe(&client, &s));
    s.on_message = on_message;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_subscribe(&client, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &s));
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_subscribe(&client, &s));   /* queued already */
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_subscribe(&client, &s));   /* subscribing */
}

/* --- Keep-alive (CONN-2) --------------------------------------------------------- */

static void test_sends_pingreq_after_the_keep_alive_and_reads_pingresp(void)
{
    uint32_t connected_at;
    uint32_t next;
    fake_packet_t k;

    connected();
    connected_at = pal.now_ms;
    next = settle();
    TEST_ASSERT_EQUAL_UINT32(connected_at + 60000U, next);   /* keep_alive_s */
    pal.now_ms = next - 1U;
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());
    pal.now_ms = next;
    next = settle();
    k = sent();
    TEST_ASSERT_EQUAL_HEX8(0xC0, k.type);   /* PINGREQ */
    TEST_ASSERT_EQUAL_UINT32(pal.now_ms + 5001U, next);   /* PINGRESP's limit */

    fake_broker_pingresp(&pal);
    pal.now_ms += 100U;
    next = settle();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT32(connected_at + 120000U, next);
}

static void test_a_missing_pingresp_loses_the_connection(void)
{
    uint32_t next;

    connected();
    pal.now_ms = settle();
    next = settle();   /* PINGREQ sent */
    pal.now_ms = next - 1U;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    pal.now_ms = next;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_PING_TIMEOUT, last_event(IOTC_EV_STATE)->u.state.reason);
}

static void test_no_pingreq_right_after_connecting_a_day_after_boot(void)
{
    start_ms = 100000000U;   /* 27 hours: past coreMQTT's receive time limit (UP-9) */
    setUp();
    connected();
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());
}

/* Count the PINGREQs sent since the tests last read; skips the rest. */
static unsigned int pingreqs_sent(void)
{
    unsigned int n = 0;
    fake_packet_t k;
    while (fake_broker_next(&pal, &sent_pos, &k)) {
        n += k.type == 0xC0U ? 1U : 0U;
    }
    return n;
}

static void test_a_qos0_sender_pings_when_the_server_is_silent(void)
{
    uint32_t connected_at;

    connected();
    connected_at = pal.now_ms;
    /* Publish every 10 s: coreMQTT's own rule never pings. */
    while (pal.now_ms - connected_at < 60000U - 10000U) {
        pal.now_ms += 10000U;
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
        TEST_ASSERT_EQUAL_UINT32(connected_at + 60000U, settle());   /* the silence's limit */
    }
    TEST_ASSERT_EQUAL_UINT(0, pingreqs_sent());
    pal.now_ms = connected_at + 60000U;
    TEST_ASSERT_EQUAL_UINT32(pal.now_ms + 5001U, settle());
    TEST_ASSERT_EQUAL_UINT(1, pingreqs_sent());

    /* No PINGRESP: the connection died silently. */
    pal.now_ms += 5001U;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_PING_TIMEOUT, last_event(IOTC_EV_STATE)->u.state.reason);
}

static void test_no_extra_pings_while_both_sides_talk(void)
{
    iotc_sub_t s = sub_on("c2d/#", 0);
    uint32_t from;

    connected();
    subscribed(&s);
    from = pal.now_ms;
    while (pal.now_ms - from < 180000U) {
        pal.now_ms += 10000U;
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
        fake_broker_publish(&pal, "c2d/x", "{}", 2, 0, 0);
        (void)settle();
    }
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT(0, pingreqs_sent());
}

static void test_keep_alive_holds_across_the_clocks_wrap(void)
{
    start_ms = 0xFFFFFFFFU - 30000U;
    setUp();
    test_sends_pingreq_after_the_keep_alive_and_reads_pingresp();
    start_ms = 0xFFFFFFFFU - 62000U;
    setUp();
    test_a_missing_pingresp_loses_the_connection();
}

/* --- Acknowledgements' time limits (CONN-4) ---------------------------------- */

static void test_a_missing_puback_loses_the_connection_and_fails_the_publish(void)
{
    uint32_t id = 0;
    uint32_t next;

    connected();
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, &id));
    next = settle();
    TEST_ASSERT_EQUAL_UINT32(pal.now_ms + IOTC_ACK_TIMEOUT_MS, next);   /* before the keep-alive's */
    pal.now_ms = next - 1U;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    pal.now_ms = next;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_STRING("puback_timeout",
                             fake_pal_log_str(&pal, fake_pal_find_log(&pal, "conn.failed"), "detail"));
    TEST_ASSERT_EQUAL_UINT32(id, last_event(IOTC_EV_PUBLISHED)->u.published.id);
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_FAILED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
}

static void test_a_missing_puback_counts_while_the_socket_is_blocked(void)
{
    static uint8_t big[IOTC_TX_QUEUE - 10 - 32];   /* leaves 10 bytes: no reading */
    iotc_msg_t m = msg;
    uint32_t sent_at;

    connected();
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    sent_at = pal.now_ms;
    pal.send_blocked = true;
    m.payload = big;
    m.payload_len = sizeof(big);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &m, NULL));
    (void)settle();
    TEST_ASSERT_TRUE(iotc_transport_tx_room(&client.net) < IOTC_READ_ROOM);
    pal.now_ms = sent_at + IOTC_ACK_TIMEOUT_MS;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_STRING("puback_timeout",
                             fake_pal_log_str(&pal, fake_pal_find_log(&pal, "conn.failed"), "detail"));
}

static void test_a_missing_suback_loses_the_connection_and_fails_the_subscription(void)
{
    iotc_sub_t s = sub_on("c2d/#", 0);

    cfg.keep_alive_s = 0;   /* no PINGREQs in the way */
    connected();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &s));
    pal.now_ms = settle();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_FALSE(last_event(IOTC_EV_SUBSCRIBED)->u.subscription.ok);
    TEST_ASSERT_EQUAL_STRING("suback_timeout",
                             fake_pal_log_str(&pal, fake_pal_find_log(&pal, "conn.failed"), "detail"));
}

/* --- Losing the connection ---------------------------------------------------------- */

static void test_a_lost_connection_fails_what_is_in_flight_and_queued(void)
{
    iotc_sub_t s = sub_on("c2d/#", 0);
    uint32_t in_flight = 0;
    uint32_t queued = 0;

    connected();
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, &in_flight));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &s));
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, &queued));
    pal.rx_closed = true;
    (void)settle();

    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT(2, count_events(IOTC_EV_PUBLISHED));
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_FAILED, events[0].u.published.result);
    TEST_ASSERT_FALSE(last_event(IOTC_EV_SUBSCRIBED)->u.subscription.ok);
    TEST_ASSERT_EQUAL_UINT32(queued, last_event(IOTC_EV_PUBLISHED)->u.published.id);
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_FAILED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
    TEST_ASSERT_EQUAL_UINT8(0, client.qos1_reserved);   /* every QoS 1 place is free again */
}

static void test_the_servers_disconnect_ends_the_connection(void)
{
    connected();
    fake_broker_disconnect(&pal, 0x8E);   /* session taken over */
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_SERVER_DISCONNECT, last_event(IOTC_EV_STATE)->u.state.reason);
}

/* --- Too large to receive (MQTT-8) ---------------------------------------------- */

static void test_a_message_too_large_is_dropped_and_the_next_one_received(void)
{
    static uint8_t big[2000];
    iotc_sub_t s = sub_on("c2d/#", 0);
    iotc_stats_t stats;
    size_t len = fake_broker_publish_len("c2d/big", sizeof(big), 0);

    connected();
    subscribed(&s);
    memset(big, 'x', sizeof(big));
    fake_broker_publish(&pal, "c2d/big", big, sizeof(big), 0, 0);
    fake_broker_publish(&pal, "c2d/small", "{}", 2, 0, 0);
    (void)settle();

    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT(len, last_event(IOTC_EV_DROPPED)->u.dropped.packet_len);
    TEST_ASSERT_EQUAL_UINT(1, n_rx);
    TEST_ASSERT_EQUAL_STRING("c2d/small", rx[0].topic);
    iotc_stats(&client, &stats);
    TEST_ASSERT_EQUAL_UINT32(1, stats.dropped);
}

static void test_a_message_too_large_is_dropped_when_it_arrives_in_pieces(void)
{
    static uint8_t big[1500];
    iotc_sub_t s = sub_on("c2d/#", 0);

    connected();
    subscribed(&s);
    pal.recv_room = 100;
    fake_broker_publish(&pal, "c2d/big", big, sizeof(big), 0, 0);
    fake_broker_publish(&pal, "c2d/small", "{}", 2, 0, 0);
    for (int i = 0; i < 10; i++) {
        pal.now_ms += 1U;
        (void)settle();
    }
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT(1, count_events(IOTC_EV_DROPPED));
    TEST_ASSERT_EQUAL_UINT(1, n_rx);
    TEST_ASSERT_EQUAL_STRING("c2d/small", rx[0].topic);
}

/* --- Bounded steps (EVT-3) ----------------------------------------------------------- */

static void test_a_step_reads_a_bounded_amount(void)
{
    iotc_sub_t s = sub_on("c2d/#", 0);
    unsigned int steps = 0;

    connected();
    subscribed(&s);
    pal.recv_room = fake_broker_publish_len("c2d/n", 2, 0);   /* one message per read */
    for (int i = 0; i < 10; i++) {
        fake_broker_publish(&pal, "c2d/n", "{}", 2, 0, 0);
    }
    TEST_ASSERT_EQUAL_UINT32(pal.now_ms, step());   /* more to do */
    TEST_ASSERT_EQUAL_UINT(IOTC_RECV_PER_STEP, n_rx);
    while (step() == pal.now_ms) {
        steps++;
        TEST_ASSERT_TRUE(steps < 10U);
    }
    TEST_ASSERT_EQUAL_UINT(10, n_rx);
}

static void test_reading_waits_while_there_is_no_room_to_answer(void)
{
    /* A publish that leaves 10 bytes in the send queue: its header is 3
     * bytes, the topic 2 + 26, the properties 1. */
    static uint8_t big[IOTC_TX_QUEUE - 10 - 32];
    iotc_sub_t s = sub_on("c2d/#", 1);
    iotc_msg_t m = msg;

    connected();
    subscribed(&s);
    pal.send_blocked = true;
    m.payload = big;
    m.payload_len = sizeof(big);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &m, NULL));
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(10, iotc_transport_tx_room(&client.net));
    fake_broker_publish(&pal, "c2d/x", "{}", 2, 1, 7);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(0, n_rx);   /* its PUBACK couldn't be sent */

    pal.send_blocked = false;
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(1, n_rx);
}

static void test_reads_no_more_than_the_room_to_answer_allows(void)
{
    /* 20 bytes of room: ten QoS 1 messages need 40 bytes of PUBACKs. */
    static uint8_t big[IOTC_TX_QUEUE - 20 - 32];
    iotc_sub_t s = sub_on("c2d/#", 1);
    iotc_msg_t m = msg;
    unsigned int pubacks = 0;
    fake_packet_t k;

    connected();
    subscribed(&s);
    pal.send_blocked = true;
    m.payload = big;
    m.payload_len = sizeof(big);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &m, NULL));
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(20, iotc_transport_tx_room(&client.net));
    for (uint16_t i = 1; i <= 10U; i++) {
        fake_broker_publish(&pal, "c2d/x", "{}", 2, 1, i);
    }
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    TEST_ASSERT_TRUE(n_rx < 10U);

    pal.send_blocked = false;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT(10, n_rx);
    (void)sent_publish();
    while (fake_broker_next(&pal, &sent_pos, &k)) {
        pubacks += k.type == 0x40U ? 1U : 0U;
    }
    TEST_ASSERT_EQUAL_UINT(10, pubacks);
}

static void test_commands_queued_by_callbacks_wait_for_the_next_step(void)
{
    connected();
    republish = true;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)step();   /* would never end if each event's publish ran in the same step */
    TEST_ASSERT_TRUE(count_events(IOTC_EV_PUBLISHED) <= IOTC_COMMAND_QUEUE_LEN);
    republish = false;
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_qos0_publish_is_sent_and_reported_sent);
    RUN_TEST(test_a_qos1_publish_is_acknowledged_by_its_puback);
    RUN_TEST(test_a_refused_publish_reports_the_servers_code_and_reason);
    RUN_TEST(test_publish_ids_count_up_per_call);
    RUN_TEST(test_publish_checks_its_arguments_at_once);
    RUN_TEST(test_a_publish_larger_than_the_servers_limit_fails_at_once);
    RUN_TEST(test_a_full_queue_fails_at_once);
    RUN_TEST(test_qos1_publishes_beyond_the_slots_fail_at_once);
    RUN_TEST(test_the_servers_receive_maximum_holds_publishes_back);
    RUN_TEST(test_a_publish_waits_for_room_to_send);
    RUN_TEST(test_a_subscription_receives_its_messages);
    RUN_TEST(test_a_message_goes_to_the_first_matching_subscription_only);
    RUN_TEST(test_a_refused_subscription_is_reported_and_forgotten);
    RUN_TEST(test_unsubscribing_stops_the_messages);
    RUN_TEST(test_subscribe_checks_its_arguments_at_once);
    RUN_TEST(test_sends_pingreq_after_the_keep_alive_and_reads_pingresp);
    RUN_TEST(test_a_missing_pingresp_loses_the_connection);
    RUN_TEST(test_no_pingreq_right_after_connecting_a_day_after_boot);
    RUN_TEST(test_a_qos0_sender_pings_when_the_server_is_silent);
    RUN_TEST(test_no_extra_pings_while_both_sides_talk);
    RUN_TEST(test_keep_alive_holds_across_the_clocks_wrap);
    RUN_TEST(test_a_missing_puback_loses_the_connection_and_fails_the_publish);
    RUN_TEST(test_a_missing_puback_counts_while_the_socket_is_blocked);
    RUN_TEST(test_a_missing_suback_loses_the_connection_and_fails_the_subscription);
    RUN_TEST(test_a_lost_connection_fails_what_is_in_flight_and_queued);
    RUN_TEST(test_the_servers_disconnect_ends_the_connection);
    RUN_TEST(test_a_message_too_large_is_dropped_and_the_next_one_received);
    RUN_TEST(test_a_message_too_large_is_dropped_when_it_arrives_in_pieces);
    RUN_TEST(test_a_step_reads_a_bounded_amount);
    RUN_TEST(test_reading_waits_while_there_is_no_room_to_answer);
    RUN_TEST(test_reads_no_more_than_the_room_to_answer_allows);
    RUN_TEST(test_commands_queued_by_callbacks_wait_for_the_next_step);
    return UNITY_END();
}
