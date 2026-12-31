/* Connected (api-design.md, section 12, step 3b): the command queue,
 * publishing at QoS 0 and 1 with result events, subscribing and
 * unsubscribing, keep-alive, messages too large for the buffer, and
 * bounded steps (API-2, API-4, MQTT-3 to MQTT-5, MQTT-8, CONN-2, CONN-4,
 * EVT-3). */
#include <stddef.h>
#include <string.h>

#include "../abi/event_layout.h"
#include "fixture.h"
#include "iotc/iotc_module.h"
#include "iotc_time.h"
#include "transport.h"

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

#if !IOTC_MQTT_V311   /* MQTT 5 only */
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
#endif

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

#if !IOTC_MQTT_V311   /* MQTT 5 only */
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
#endif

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

#if !IOTC_MQTT_V311   /* MQTT 5 only */
static void receive_max_1(void)
{
    fake_broker_connack_receive_max(&pal, 1);
}

static void test_the_servers_receive_maximum_holds_publishes_back(void)
{
    fake_publish_t p;
    iotc_conn_info_t info;

    connect_with(receive_max_1);
    iotc_module_conn_info(&client, &info);
    TEST_ASSERT_EQUAL_UINT16(1, info.server_receive_max);   /* IOTC_EV_CONNECTED's too: test_connect.c */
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
#endif

#if !IOTC_MQTT_V311   /* MQTT 5 only: a server's limits in CONNACK (3.2.2.3) */
/* A publish the server's limits forbid fails, nothing is sent, and the
 * connection stays: what is allowed still goes. */
static void forbidden_publish_fails_and_the_rest_goes(iotc_msg_t forbidden)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &forbidden, NULL));
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_FAILED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_NOT_ALLOWED, last_event(IOTC_EV_PUBLISHED)->u.published.why);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    TEST_ASSERT_EQUAL_UINT8(0, sent_publish().qos);
}

static void test_a_qos1_publish_to_a_server_of_qos_0_fails_and_the_connection_stays(void)
{
    static const uint8_t max_qos_0[] = { 0x24, 0x00 };
    iotc_msg_t m = msg;

    connected_with_limits(max_qos_0, sizeof(max_qos_0));
    m.qos = 1;
    forbidden_publish_fails_and_the_rest_goes(m);
}

static void test_a_retained_publish_to_a_server_without_retain_fails_and_the_connection_stays(void)
{
    static const uint8_t no_retain[] = { 0x25, 0x00 };
    iotc_msg_t m = msg;

    connected_with_limits(no_retain, sizeof(no_retain));
    m.retain = true;
    forbidden_publish_fails_and_the_rest_goes(m);
}

/* The server's keep-alive replaces ours (3.2.2.3.14): PINGREQ after it. */
static void pings_after(uint32_t keep_alive_ms)
{
    uint32_t connected_at = pal.now_ms;

    while (pal.now_ms - connected_at < keep_alive_ms - 1U) {   /* other timers, the stable connection's, between */
        uint32_t next = settle();
        pal.now_ms = next - connected_at < keep_alive_ms - 1U ? next : connected_at + keep_alive_ms - 1U;
    }
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());
    pal.now_ms = connected_at + keep_alive_ms;
    (void)settle();
    TEST_ASSERT_EQUAL_HEX8(0xC0, sent().type);   /* PINGREQ */
}

static void test_a_servers_shorter_keep_alive_is_kept(void)
{
    static const uint8_t keep_alive_10[] = { 0x13, 0x00, 0x0A };

    connected_with_limits(keep_alive_10, sizeof(keep_alive_10));
    pings_after(10000U);
}

/* A server may ask for more pings than we want, never for fewer: how soon
 * a dead connection is found is the device's to say (CONN-2). MQTT 5 allows
 * a PINGREQ at any time, whatever the keep-alive (3.1.2.10). */
static void test_a_servers_longer_keep_alive_doesnt_delay_our_ping(void)
{
    static const uint8_t keep_alive_120[] = { 0x13, 0x00, 0x78 };

    connected_with_limits(keep_alive_120, sizeof(keep_alive_120));
    pings_after(60000U);   /* keep_alive_s */
}

static void test_a_servers_longest_keep_alive_doesnt_delay_our_ping(void)
{
    static const uint8_t keep_alive_65535[] = { 0x13, 0xFF, 0xFF };

    connected_with_limits(keep_alive_65535, sizeof(keep_alive_65535));
    pings_after(60000U);
}

static void test_a_servers_keep_alive_of_0_doesnt_turn_our_pings_off(void)
{
    static const uint8_t keep_alive_0[] = { 0x13, 0x00, 0x00 };
    uint32_t next;

    connected_with_limits(keep_alive_0, sizeof(keep_alive_0));
    pings_after(60000U);
    next = settle();   /* no PINGRESP: the connection died silently */
    pal.now_ms = next;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_PING_TIMEOUT, last_event(IOTC_EV_STATE)->u.state.reason);
}

/* An application that wants no pings gets the server's keep-alive, if it
 * has one, and else none. */
static void test_without_a_keep_alive_of_ours_the_servers_is_kept(void)
{
    static const uint8_t keep_alive_120[] = { 0x13, 0x00, 0x78 };

    cfg.keep_alive_s = 0;
    connected_with_limits(keep_alive_120, sizeof(keep_alive_120));
    pings_after(120000U);
}

static void test_no_keep_alive_on_either_side_is_no_pings(void)
{
    static const uint8_t keep_alive_0[] = { 0x13, 0x00, 0x00 };

    cfg.keep_alive_s = 0;
    connected_with_limits(keep_alive_0, sizeof(keep_alive_0));
    for (int i = 0; i < 24; i++) {
        pal.now_ms += 3600000U / 24U;
        (void)settle();
    }
    TEST_ASSERT_TRUE(nothing_more_sent());   /* an hour, and no PINGREQ */
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
}

/* A CONNACK leaves out what it doesn't limit (MQTT 5, 3.2.2.3): the last
 * server's limits don't hold on the next connection (UP-15). */
static void test_a_servers_limits_end_with_its_connection(void)
{
    static const uint8_t limits[] = {
        0x27, 0x00, 0x00, 0x00, 0x80,   /* Maximum Packet Size 128 */
        0x21, 0x00, 0x01,               /* Receive Maximum 1 */
        0x24, 0x00, 0x25, 0x00, 0x28, 0x00,   /* QoS 0, no retain, no wildcards */
    };
    static uint8_t big[300];
    iotc_msg_t m = msg;
    iotc_sub_t wild = sub_on("a/+", 0);
    iotc_conn_info_t info;
    fake_publish_t p;

    connected_with_limits(limits, sizeof(limits));
    lose();
    reconnect(false);   /* a CONNACK that limits nothing */
    iotc_module_conn_info(&client, &info);
    TEST_ASSERT_EQUAL_UINT16(UINT16_MAX, info.server_receive_max);
    TEST_ASSERT_EQUAL_UINT8(1, info.server_max_qos);
    TEST_ASSERT_TRUE(info.server_retain);
    TEST_ASSERT_TRUE(info.server_wildcards);

    m.payload = big;
    m.payload_len = sizeof(big);
    m.qos = 1;
    m.retain = true;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &m, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &m, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &wild));
    (void)settle();
    p = sent_publish();   /* larger than 128, QoS 1, retained */
    TEST_ASSERT_EQUAL_size_t(sizeof(big), p.payload_len);
    TEST_ASSERT_EQUAL_UINT8(1, p.qos);
    TEST_ASSERT_TRUE(p.retain);
    TEST_ASSERT_EQUAL_size_t(sizeof(big), sent_publish().payload_len);   /* the second, not held at 1 */
    (void)sent_sub(0x80, "a/+");
}

static void test_a_wildcard_subscription_to_a_server_without_them_fails_and_the_connection_stays(void)
{
    static const uint8_t no_wildcards[] = { 0x28, 0x00 };
    iotc_sub_t wild = sub_on("a/+", 0);
    iotc_sub_t plain = sub_on("a/b", 0);

    connected_with_limits(no_wildcards, sizeof(no_wildcards));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &wild));
    (void)settle();
    TEST_ASSERT_FALSE(last_event(IOTC_EV_SUBSCRIBED)->u.subscription.ok);
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_NOT_ALLOWED, last_event(IOTC_EV_SUBSCRIBED)->u.subscription.why);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &plain));
    (void)settle();
    (void)sent_sub(0x80, "a/b");
}
#endif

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

#if !IOTC_MQTT_V311   /* MQTT 5 only */
/* The forwarder's subscription (FWD-12): retained messages only for a new
 * subscription, with their flag as published. Kept when it is made again
 * after a lost session. */
static void test_a_subscriptions_retain_options_are_sent(void)
{
    iotc_sub_t s = sub_on("c2d/SX100-000300/fwd/#", 1);
    uint8_t options = 0;
    uint16_t packet_id = 0;
    char filter[64];
    fake_packet_t k;

    connected();
    s.retain_handling = IOTC_RETAIN_SEND_IF_NEW;
    s.retain_as_published = true;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &s));
    (void)settle();
    k = sent();
    TEST_ASSERT_TRUE(fake_broker_parse_sub(&k, &packet_id, filter, sizeof(filter), &options));
    TEST_ASSERT_EQUAL_HEX8(0x19, options);   /* QoS 1, Retain As Published (bit 3), Retain Handling 1 (bits 4-5) */
    fake_broker_suback(&pal, packet_id, 1, NULL);
    (void)settle();

    lose();
    reconnect(false);   /* the session lost: subscribed again (MQTT-6) */
    k = sent();
    TEST_ASSERT_TRUE(fake_broker_parse_sub(&k, &packet_id, filter, sizeof(filter), &options));
    TEST_ASSERT_EQUAL_HEX8(0x19, options);
}
#endif

static void test_retain_options_are_checked(void)
{
    iotc_sub_t none = sub_on("c2d/SX100-000300/fwd/a", 1);
    iotc_sub_t dont = sub_on("c2d/SX100-000300/fwd/b", 1);
    iotc_sub_t rap = sub_on("c2d/SX100-000300/fwd/c", 1);

    connected();
    none.retain_handling = 3;   /* none such */
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_subscribe(&client, &none));
    dont.retain_handling = IOTC_RETAIN_DONT_SEND;   /* MQTT 3.1.1 has neither option */
    TEST_ASSERT_EQUAL_INT(IOTC_MQTT_V311 ? IOTC_E_ARG : IOTC_OK, iotc_subscribe(&client, &dont));
    rap.retain_as_published = true;
    TEST_ASSERT_EQUAL_INT(IOTC_MQTT_V311 ? IOTC_E_ARG : IOTC_OK, iotc_subscribe(&client, &rap));
}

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
    TEST_ASSERT_EQUAL_HEX8(0x01, options);   /* QoS 1, and MQTT's default retain options */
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
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_NONE, e->u.subscription.why);   /* the server's word: in server */
    TEST_ASSERT_EQUAL_UINT8(FAKE_SUBACK_REFUSED(0x87), e->u.subscription.server.code);
    TEST_ASSERT_EQUAL_UINT16(IOTC_MQTT_V311 ? 0 : 14, e->u.subscription.server.string_len);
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
        TEST_ASSERT_TRUE_MESSAGE(iotc_topic_filter_ok(NULL, good[i], strlen(good[i])), good[i]);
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
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_SESSION_LOST, last_event(IOTC_EV_PUBLISHED)->u.published.why);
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

/* MQTT-11: a send the transport fails says so, and the connection ends. */
static void test_a_publish_the_transport_fails_says_send(void)
{
    uint32_t id = 0;

    connected();
    pal.closed = true;   /* the socket fails the next send */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, &id));
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(id, last_event(IOTC_EV_PUBLISHED)->u.published.id);
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_FAILED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_SEND, last_event(IOTC_EV_PUBLISHED)->u.published.why);
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
}

static void test_a_subscription_the_transport_fails_says_send(void)
{
    iotc_sub_t s = sub_on("c2d/#", 0);

    connected();
    pal.closed = true;   /* the socket fails the next send */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &s));
    (void)settle();
    TEST_ASSERT_FALSE(last_event(IOTC_EV_SUBSCRIBED)->u.subscription.ok);
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_SEND, last_event(IOTC_EV_SUBSCRIBED)->u.subscription.why);
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
}

/* The reason sits in what was padding: no field of the event moves, and
 * it keeps its size, so an application built before it reads the same
 * (MQTT-11). event_layout.h holds the structs as they were, and checks it
 * when compiled, here for the host and in the firmware build for the
 * Cortex-M4; this test says so where the tests are read. */
static void test_the_reason_moves_no_field_and_keeps_the_events_size(void)
{
    TEST_ASSERT_EQUAL_size_t(sizeof(union old_u), sizeof(((iotc_event_t *)0)->u));
    TEST_ASSERT_EQUAL_size_t(offsetof(union old_u, disconnected), offsetof(union old_u, published));
    TEST_ASSERT_EQUAL_size_t(offsetof(union old_u, published), offsetof(union old_u, subscription));
    TEST_ASSERT_EQUAL_size_t(offsetof(struct old_disconnected, reason), AT(disconnected, reason));
    TEST_ASSERT_EQUAL_size_t(offsetof(struct old_disconnected, server), AT(disconnected, server));
    TEST_ASSERT_EQUAL_size_t(offsetof(struct old_disconnected, tls_error), AT(disconnected, tls_error));
    TEST_ASSERT_EQUAL_size_t(offsetof(struct old_disconnected, retry_in_ms), AT(disconnected, retry_in_ms));
    TEST_ASSERT_EQUAL_size_t(offsetof(struct old_published, id), AT(published, id));
    TEST_ASSERT_EQUAL_size_t(offsetof(struct old_published, result), AT(published, result));
    TEST_ASSERT_EQUAL_size_t(offsetof(struct old_published, server), AT(published, server));
    TEST_ASSERT_EQUAL_size_t(offsetof(struct old_subscription, sub), AT(subscription, sub));
    TEST_ASSERT_EQUAL_size_t(offsetof(struct old_subscription, ok), AT(subscription, ok));
    TEST_ASSERT_EQUAL_size_t(offsetof(struct old_subscription, granted_qos), AT(subscription, granted_qos));
    TEST_ASSERT_EQUAL_size_t(offsetof(struct old_subscription, server), AT(subscription, server));
}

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
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_SESSION_LOST, events[0].u.published.why);   /* in flight: it may have arrived */
    TEST_ASSERT_FALSE(last_event(IOTC_EV_SUBSCRIBED)->u.subscription.ok);
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_DISCONNECTED, last_event(IOTC_EV_SUBSCRIBED)->u.subscription.why);
    TEST_ASSERT_EQUAL_UINT32(queued, last_event(IOTC_EV_PUBLISHED)->u.published.id);
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_FAILED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_DISCONNECTED, last_event(IOTC_EV_PUBLISHED)->u.published.why);   /* never went */
    TEST_ASSERT_EQUAL_UINT8(0, client.qos1_reserved);   /* every QoS 1 place is free again */
}

#if !IOTC_MQTT_V311   /* MQTT 5 only */
static void test_the_servers_disconnect_ends_the_connection(void)
{
    connected();
    fake_broker_disconnect(&pal, 0x8E);   /* session taken over */
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_SERVER_DISCONNECT, last_event(IOTC_EV_STATE)->u.state.reason);
}
#endif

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

/* A server keeps a QoS 1 message until its PUBACK: without one, it sends the
 * message again on each connection, and each takes one of the places it has
 * for this device, until nothing at QoS 1 arrives any more. So a dropped one
 * is acknowledged too: in MQTT 5 with 0x83, "not willing to accept it", in
 * MQTT 3.1.1 with the only PUBACK there is. */
static void acknowledged_as_dropped(uint16_t packet_id)
{
    fake_packet_t k = sent();
    uint16_t id = 0;

    TEST_ASSERT_TRUE(fake_broker_parse_puback(&k, &id));
    TEST_ASSERT_EQUAL_UINT16(packet_id, id);
#if !IOTC_MQTT_V311
    TEST_ASSERT_GREATER_OR_EQUAL_UINT(3, k.len);
    TEST_ASSERT_EQUAL_HEX8(0x83, k.body[2]);
#endif
}

static uint8_t too_large[1100];   /* over IOTC_MQTT_BUFFER */

static void test_a_qos1_message_too_large_is_acknowledged(void)
{
    iotc_sub_t s = sub_on("c2d/#", 1);

    connected();
    subscribed(&s);
    fake_broker_publish(&pal, "c2d/big", too_large, sizeof(too_large), 1, 0x1234);
    fake_broker_publish(&pal, "c2d/small", "{}", 2, 1, 0x1235);
    (void)settle();

    acknowledged_as_dropped(0x1234);
    {
        fake_packet_t k = sent();
        uint16_t id = 0;
        TEST_ASSERT_TRUE(fake_broker_parse_puback(&k, &id));
        TEST_ASSERT_EQUAL_UINT16(0x1235, id);
    }
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT(1, count_events(IOTC_EV_DROPPED));
    TEST_ASSERT_EQUAL_UINT(1, n_rx);   /* the small one only */
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
}

/* Wherever the packet is cut, also inside its topic and its packet ID. */
static void test_a_qos1_message_too_large_is_acknowledged_when_it_arrives_in_pieces(void)
{
    static const size_t pieces[] = { 1, 2, 3, 5, 7, 11, 13, 100 };

    for (size_t i = 0; i < sizeof(pieces) / sizeof(pieces[0]); i++) {
        iotc_sub_t s = sub_on("c2d/#", 1);

        setUp();
        connected();
        subscribed(&s);
        pal.recv_room = pieces[i];
        fake_broker_publish(&pal, "c2d/big", too_large, sizeof(too_large), 1, 0x1234);
        for (int n = 0; n < 10; n++) {
            pal.now_ms += 1U;
            (void)settle();
        }
        acknowledged_as_dropped(0x1234);
        TEST_ASSERT_TRUE(nothing_more_sent());
        TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    }
}

/* The packet ID comes after the topic, so it can lie past the buffer's end. */
static void test_a_topic_larger_than_the_buffer_is_acknowledged(void)
{
    static char topic[1200];
    iotc_sub_t s = sub_on("#", 1);

    memset(topic, 'x', sizeof(topic) - 1U);   /* the rest is 0: a string */
    topic[3] = '/';
    connected();
    subscribed(&s);
    fake_broker_publish(&pal, topic, "{}", 2, 1, 0x1234);
    (void)settle();
    acknowledged_as_dropped(0x1234);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
}

static void test_a_qos0_message_too_large_isnt_acknowledged(void)
{
    iotc_sub_t s = sub_on("c2d/#", 1);

    connected();
    subscribed(&s);
    fake_broker_publish(&pal, "c2d/big", too_large, sizeof(too_large), 0, 0);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(1, count_events(IOTC_EV_DROPPED));
    TEST_ASSERT_TRUE(nothing_more_sent());
}

/* What follows the length isn't a message: no packet ID is made up from it. */
static void test_a_topic_past_the_packets_end_isnt_acknowledged(void)
{
    static const uint8_t raw[1203] = { 0x32, 0xB0, 0x09, 0xFF, 0xF0 };   /* 1,200 bytes, a topic of 65,520 */
    iotc_sub_t s = sub_on("c2d/#", 1);

    connected();
    subscribed(&s);
    fake_pal_server_sends(&pal, raw, sizeof(raw));
    fake_broker_publish(&pal, "c2d/small", "{}", 2, 0, 0);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(1, count_events(IOTC_EV_DROPPED));
    TEST_ASSERT_TRUE(nothing_more_sent());
}

/* The connection ends inside the packet: its ID means nothing on the next. */
static void test_a_message_too_large_cut_by_a_lost_connection_isnt_acknowledged_on_the_next(void)
{
    static const uint8_t raw[] = { 0x32, 0xB0, 0x09, 0x00, 0x07, 'c', '2', 'd', '/', 'b', 'i', 'g', 0x12 };
    iotc_sub_t s = sub_on("c2d/#", 1);

    cfg.clean_session = false;
    connected();
    subscribed(&s);
    fake_pal_server_sends(&pal, raw, sizeof(raw));   /* up to the first half of its packet ID */
    (void)settle();
    lose();
    reconnect(true);
    fake_broker_publish(&pal, "c2d/small", "{}", 2, 0, 0);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(1, n_rx);
    TEST_ASSERT_TRUE(nothing_more_sent());
}

/* --- MQTT 5's properties (FWD-13) ------------------------------------------- */

#if !IOTC_MQTT_V311
static void test_a_publishs_properties_are_sent(void)
{
    static const iotc_props_t props = { "application/json", 16, 1, 60 };
    fake_publish_t p;

    connected();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));   /* none */
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_EQUAL_INT(-1, p.payload_format);
    TEST_ASSERT_EQUAL_INT64(-1, p.expiry_s);
    TEST_ASSERT_FALSE(p.has_content_type);

    msg.props = &props;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_EQUAL_INT(1, p.payload_format);
    TEST_ASSERT_EQUAL_INT64(60, p.expiry_s);
    TEST_ASSERT_EQUAL_STRING("application/json", p.content_type);
    TEST_ASSERT_EQUAL_MEMORY(payload, p.payload, msg.payload_len);
}

static void test_the_expiry_counts_down_and_a_publish_that_ran_out_isnt_sent(void)
{
    static const iotc_props_t props = { NULL, 0, 0, 10 };
    fake_publish_t p;

    cfg.clean_session = false;   /* the session keeps QoS 1 publishes to send again */
    cfg.session_expiry_s = 3600;
    connected();
    msg.props = &props;
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    pal.now_ms += 3500U;   /* waited in the queue */
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_EQUAL_INT64(7, p.expiry_s);   /* what is left, in whole seconds */
    TEST_ASSERT_EQUAL_INT(-1, p.payload_format);

    /* Sent again after a reconnect: less again. */
    lose();
    pal.now_ms += 3000U;
    reconnect(true);
    p = sent_publish();
    TEST_ASSERT_TRUE(p.dup);
    TEST_ASSERT_TRUE(p.expiry_s <= 4);
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();

    /* One that runs out while the connection is down. */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    (void)sent_publish();
    lose();
    pal.now_ms += 11000U;
    reconnect(true);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_EXPIRED, last_event(IOTC_EV_PUBLISHED)->u.published.result);

    /* And one that runs out in the queue: QoS 0. */
    msg.qos = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    pal.now_ms += 10000U;
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_EXPIRED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
}

static void test_properties_are_checked_at_once(void)
{
    static const char long_type[IOTC_CONTENT_TYPE_MAX + 1] = { 0 };
    static const struct {
        const char *type;
        uint16_t len;
        uint8_t format;
        iotc_status_t expected;
    } cases[] = {
        { "text/plain", 10, 2, IOTC_E_ARG },                       /* format 2 */
        { "a\xC0\xAF", 3, 1, IOTC_E_ARG },                        /* an overlong '/' */
        { "a\0b", 3, 1, IOTC_E_ARG },                              /* U+0000 */
        { "\xED\xA0\x80", 3, 1, IOTC_E_ARG },                     /* a surrogate */
        { "\xE2\x82", 2, 1, IOTC_E_ARG },                          /* cut short */
        { long_type, IOTC_CONTENT_TYPE_MAX + 1, 1, IOTC_E_ARG },   /* too long */
        { "t\xC3\xA9l\xC3\xA9metrie/\xF0\x9F\x8C\xA1", 17, 1, IOTC_OK },   /* accents and an emoji */
    };
    static iotc_props_t props;   /* the fixture's msg keeps a pointer to it */

    connected();
    msg.props = &props;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        memset(&props, 0, sizeof(props));
        props.content_type = cases[i].type;
        props.content_type_len = cases[i].len;
        props.payload_format = cases[i].format;
        TEST_ASSERT_EQUAL_INT_MESSAGE(cases[i].expected, iotc_publish(&client, &msg, NULL), cases[i].type);
    }
}

static void test_a_received_messages_properties_are_given(void)
{
    iotc_sub_t s = sub_on("c2d/SX100-000300/#", 1);

    connected();
    subscribed(&s);
    fake_broker_publish_props(&pal, "c2d/SX100-000300/cmd", "x", 1, 0, 0, "text/plain", 1, 30, true);
    fake_broker_publish(&pal, "c2d/SX100-000300/cmd", "y", 1, 0, 0);
    fake_broker_publish_props(&pal, "c2d/SX100-000300/cmd", "z", 1, 0, 0, NULL, -1, 0, true);   /* another only */
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(3, n_rx);
    TEST_ASSERT_TRUE(rx[0].has_props);
    TEST_ASSERT_EQUAL_STRING("text/plain", rx[0].content_type);
    TEST_ASSERT_EQUAL_UINT8(1, rx[0].payload_format);
    TEST_ASSERT_EQUAL_UINT32(30, rx[0].expiry_s);
    TEST_ASSERT_FALSE(rx[1].has_props);
    TEST_ASSERT_FALSE(rx[2].has_props);
}
#else
static void test_the_mqtt311_build_refuses_properties(void)
{
    static const iotc_props_t props = { NULL, 0, 0, 60 };

    connected();
    msg.props = &props;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_publish(&client, &msg, NULL));
}
#endif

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
     * bytes, the topic 2 + 26, the properties 1 in MQTT 5. */
    static uint8_t big[IOTC_TX_QUEUE - 10 - 31 - FAKE_PROPS_LEN];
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
    static uint8_t big[IOTC_TX_QUEUE - 20 - 31 - FAKE_PROPS_LEN];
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
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_publishs_properties_are_sent);
    RUN_TEST(test_the_expiry_counts_down_and_a_publish_that_ran_out_isnt_sent);
    RUN_TEST(test_properties_are_checked_at_once);
    RUN_TEST(test_a_received_messages_properties_are_given);
#else
    RUN_TEST(test_the_mqtt311_build_refuses_properties);
#endif
    RUN_TEST(test_a_qos0_publish_is_sent_and_reported_sent);
    RUN_TEST(test_a_qos1_publish_is_acknowledged_by_its_puback);
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_refused_publish_reports_the_servers_code_and_reason);
#endif
    RUN_TEST(test_publish_ids_count_up_per_call);
    RUN_TEST(test_publish_checks_its_arguments_at_once);
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_publish_larger_than_the_servers_limit_fails_at_once);
#endif
    RUN_TEST(test_a_full_queue_fails_at_once);
    RUN_TEST(test_qos1_publishes_beyond_the_slots_fail_at_once);
#if !IOTC_MQTT_V311
    RUN_TEST(test_the_servers_receive_maximum_holds_publishes_back);
    RUN_TEST(test_a_qos1_publish_to_a_server_of_qos_0_fails_and_the_connection_stays);
    RUN_TEST(test_a_retained_publish_to_a_server_without_retain_fails_and_the_connection_stays);
    RUN_TEST(test_a_servers_shorter_keep_alive_is_kept);
    RUN_TEST(test_a_servers_longer_keep_alive_doesnt_delay_our_ping);
    RUN_TEST(test_a_servers_longest_keep_alive_doesnt_delay_our_ping);
    RUN_TEST(test_a_servers_keep_alive_of_0_doesnt_turn_our_pings_off);
    RUN_TEST(test_without_a_keep_alive_of_ours_the_servers_is_kept);
    RUN_TEST(test_no_keep_alive_on_either_side_is_no_pings);
    RUN_TEST(test_a_wildcard_subscription_to_a_server_without_them_fails_and_the_connection_stays);
    RUN_TEST(test_a_servers_limits_end_with_its_connection);
#endif
    RUN_TEST(test_a_publish_waits_for_room_to_send);
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_subscriptions_retain_options_are_sent);
#endif
    RUN_TEST(test_retain_options_are_checked);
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
    RUN_TEST(test_a_publish_the_transport_fails_says_send);
    RUN_TEST(test_a_subscription_the_transport_fails_says_send);
    RUN_TEST(test_the_reason_moves_no_field_and_keeps_the_events_size);
    RUN_TEST(test_a_lost_connection_fails_what_is_in_flight_and_queued);
#if !IOTC_MQTT_V311
    RUN_TEST(test_the_servers_disconnect_ends_the_connection);
#endif
    RUN_TEST(test_a_message_too_large_is_dropped_and_the_next_one_received);
    RUN_TEST(test_a_message_too_large_is_dropped_when_it_arrives_in_pieces);
    RUN_TEST(test_a_qos1_message_too_large_is_acknowledged);
    RUN_TEST(test_a_qos1_message_too_large_is_acknowledged_when_it_arrives_in_pieces);
    RUN_TEST(test_a_topic_larger_than_the_buffer_is_acknowledged);
    RUN_TEST(test_a_qos0_message_too_large_isnt_acknowledged);
    RUN_TEST(test_a_topic_past_the_packets_end_isnt_acknowledged);
    RUN_TEST(test_a_message_too_large_cut_by_a_lost_connection_isnt_acknowledged_on_the_next);
    RUN_TEST(test_a_step_reads_a_bounded_amount);
    RUN_TEST(test_reading_waits_while_there_is_no_room_to_answer);
    RUN_TEST(test_reads_no_more_than_the_room_to_answer_allows);
    RUN_TEST(test_commands_queued_by_callbacks_wait_for_the_next_step);
    return UNITY_END();
}
