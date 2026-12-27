/* What the client counts and measures for operations (LOG-5, HLT-3;
 * api-design.md, section 47): why attempts and connections end, what
 * becomes of each message, and the peaks since they were last taken. The
 * fixture checks the counters' sums after every test, here and elsewhere. */
#include <string.h>

#include "fixture.h"

static uint32_t ended(iotc_reason_t why)
{
    iotc_stats_t s;

    iotc_stats(&client, &s);
    return s.ended[why];
}

static uint32_t ended_in_all(void)
{
    uint32_t n = 0;

    for (unsigned int i = 0; i < IOTC_REASONS; i++) {
        n += ended((iotc_reason_t)i);
    }
    return n;
}

static void assert_messages(uint32_t published, uint32_t not_published)
{
    iotc_stats_t s;

    iotc_stats(&client, &s);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(published, s.published, "published");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(not_published, s.not_published, "not_published");
}

static iotc_peaks_t take(void)
{
    iotc_peaks_t p;

    memset(&p, 0xA5, sizeof(p));
    iotc_peaks_take(&client, &p);
    return p;
}

/* --- Why attempts and connections end --------------------------------------------- */

static void test_each_attempt_that_fails_counts_its_reason(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    pal.resolve_result = -1;
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(1, ended(IOTC_REASON_RESOLVE));

    pal.now_ms = client.deadline_ms;
    pal.resolve_result = 0;
    pal.connect_result = -1;
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(1, ended(IOTC_REASON_TCP));

    pal.now_ms = client.deadline_ms;
    pal.connect_result = 0;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_MQTT_CONNECTING, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT32(2, ended_in_all());        /* the third goes on */
    pal.now_ms += IOTC_CONNACK_TIMEOUT_MS;
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(1, ended(IOTC_REASON_CONNACK_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT32(3, ended_in_all());
}

static void test_each_connection_that_ends_counts_its_reason(void)
{
    connected();
    TEST_ASSERT_EQUAL_UINT32(0, ended_in_all());
    lose();
    TEST_ASSERT_EQUAL_UINT32(1, ended(IOTC_REASON_LOST));
    reconnect(false);
    lose();
    TEST_ASSERT_EQUAL_UINT32(2, ended(IOTC_REASON_LOST));
    reconnect(false);
    pal.now_ms = settle();          /* PINGREQ */
    pal.now_ms = settle();          /* and no PINGRESP */
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(1, ended(IOTC_REASON_PING_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT32(3, ended_in_all());
}

/* The application's own end counts too, once, in every state, and between
 * two attempts there is nothing to end. */
static void test_the_applications_disconnect_ends_only_what_is_there(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_disconnect(&client));
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(0, ended_in_all());        /* idle */

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    pal.resolve_result = IOTC_PAL_PENDING;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_RESOLVING, iotc_state(&client));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_disconnect(&client));
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(1, ended(IOTC_REASON_APP));

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    pal.resolve_result = -1;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_disconnect(&client));
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_IDLE, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT32(1, ended(IOTC_REASON_APP));
    TEST_ASSERT_EQUAL_UINT32(2, ended_in_all());

    connected();                    /* a new client: from nothing */
    TEST_ASSERT_EQUAL_UINT32(0, ended_in_all());
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_disconnect(&client));
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(1, ended(IOTC_REASON_APP));
    TEST_ASSERT_EQUAL_UINT32(1, ended_in_all());
}

/* --- What becomes of each message -------------------------------------------------- */

static void test_a_message_counts_once_it_has_its_result(void)
{
    connected();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    assert_messages(0, 0);
    (void)settle();
    assert_messages(1, 0);          /* QoS 0: sent */
    (void)sent();

    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    assert_messages(1, 0);
    fake_broker_puback(&pal, sent_publish().packet_id, 0, NULL);
    (void)settle();
    assert_messages(2, 0);          /* QoS 1: acknowledged */

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    lose();
    assert_messages(2, 1);          /* in flight when a clean session ended */
}

static void test_a_message_never_taken_isnt_counted(void)
{
    connected();
    msg.topic = "d2c/#";
    msg.topic_len = 5;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_publish(&client, &msg, NULL));
    (void)settle();
    assert_messages(0, 0);
}

#if !IOTC_MQTT_V311
static void test_a_refused_and_an_expired_message_are_not_published(void)
{
    iotc_props_t props;

    connected();
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    fake_broker_puback(&pal, sent_publish().packet_id, 0x87, NULL);
    (void)settle();
    assert_messages(0, 1);

    memset(&props, 0, sizeof(props));
    props.expiry_s = 1;
    msg.qos = 0;
    msg.props = &props;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    pal.now_ms += 2000U;            /* in the queue too long */
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_EXPIRED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
    assert_messages(0, 2);
}
#endif

/* --- The round trip ------------------------------------------------------------------ */

/* A PINGREQ, answered after ms. */
static void ping_answered_after(uint32_t ms)
{
    pal.now_ms = settle();
    (void)settle();
    TEST_ASSERT_TRUE(client.mqtt.waitingForPingResp);
    pal.now_ms += ms;
    fake_broker_pingresp(&pal);
    (void)settle();
    TEST_ASSERT_FALSE(client.mqtt.waitingForPingResp);
}

static void test_the_shortest_and_the_longest_round_trip_are_kept(void)
{
    iotc_peaks_t p;

    connected();
    p = take();
    TEST_ASSERT_EQUAL_UINT32(0, p.rtt_min_ms);          /* not measured yet */
    TEST_ASSERT_EQUAL_UINT32(0, p.rtt_max_ms);

    ping_answered_after(230);
    ping_answered_after(40);
    ping_answered_after(1900);
    p = take();
    TEST_ASSERT_EQUAL_UINT32(40, p.rtt_min_ms);
    TEST_ASSERT_EQUAL_UINT32(1900, p.rtt_max_ms);
    TEST_ASSERT_EQUAL_UINT32(0, p.ack_max_ms);

    ping_answered_after(0);         /* measured, so not 0 */
    p = take();
    TEST_ASSERT_EQUAL_UINT32(1, p.rtt_min_ms);
    TEST_ASSERT_EQUAL_UINT32(1, p.rtt_max_ms);
}

static void test_an_answer_to_no_ping_isnt_measured(void)
{
    iotc_peaks_t p;

    connected();
    pal.now_ms += 7000U;
    fake_broker_pingresp(&pal);
    (void)settle();
    ping_answered_after(50);
    pal.now_ms += 7000U;
    fake_broker_pingresp(&pal);     /* a second answer to it */
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    p = take();
    TEST_ASSERT_EQUAL_UINT32(50, p.rtt_min_ms);
    TEST_ASSERT_EQUAL_UINT32(50, p.rtt_max_ms);
}

/* The next connection's first answer isn't one to the old PINGREQ. */
static void test_a_ping_never_answered_isnt_measured(void)
{
    connected();
    pal.now_ms = settle();
    pal.now_ms = settle();
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(1, ended(IOTC_REASON_PING_TIMEOUT));
    sent_pos = pal.tx_len;          /* the PINGREQ */
    reconnect(false);
    pal.now_ms += 100U;
    fake_broker_pingresp(&pal);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(0, take().rtt_max_ms);
}

/* --- The wait for a PUBACK ------------------------------------------------------------- */

static uint16_t publish_qos1(void)
{
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    return sent_publish().packet_id;
}

static void test_the_longest_wait_for_a_puback_is_kept(void)
{
    static const uint32_t waits[] = { 120, 5200, 0 };

    connected();
    for (size_t i = 0; i < 3U; i++) {
        uint16_t packet_id = publish_qos1();

        pal.now_ms += waits[i];
        fake_broker_puback(&pal, packet_id, 0, NULL);
        (void)settle();
    }
    TEST_ASSERT_EQUAL_UINT32(5200, take().ack_max_ms);
}

#if !IOTC_MQTT_V311
static void test_a_refusal_is_an_answer_too(void)
{
    uint16_t packet_id;

    connected();
    packet_id = publish_qos1();
    pal.now_ms += 300U;
    fake_broker_puback(&pal, packet_id, 0x87, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(300, take().ack_max_ms);
}
#endif

/* Else the worst wait would be the one never seen. */
static void test_a_puback_that_never_comes_counts_as_the_wait_for_it(void)
{
    connected();
    (void)publish_qos1();
    pal.now_ms += IOTC_ACK_TIMEOUT_MS;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT32(IOTC_ACK_TIMEOUT_MS, take().ack_max_ms);
}

/* Counted from the resend: the time offline isn't the cloud's. */
static void test_the_time_offline_isnt_a_wait_for_a_puback(void)
{
    uint16_t packet_id;

    cfg.clean_session = false;
    cfg.session_expiry_s = 86400;
    connected();
    (void)publish_qos1();
    pal.now_ms += 10U;
    lose();
    pal.now_ms += 3600000U;
    reconnect(true);
    packet_id = sent_publish().packet_id;
    pal.now_ms += 70U;
    fake_broker_puback(&pal, packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(70, take().ack_max_ms);
}

/* --- Taking them ----------------------------------------------------------------------- */

/* A module takes the peaks for its report. The report's own PUBACK, and
 * whatever comes before it, belong to the next one. */
static void test_what_comes_after_taking_belongs_to_the_next(void)
{
    uint16_t packet_id;
    iotc_peaks_t p;

    connected();
    ping_answered_after(900);
    (void)sent();                   /* PINGREQ */
    TEST_ASSERT_EQUAL_UINT32(900, take().rtt_max_ms);
    packet_id = publish_qos1();
    pal.now_ms += 2500U;
    fake_broker_puback(&pal, packet_id, 0, NULL);
    (void)settle();
    p = take();
    TEST_ASSERT_EQUAL_UINT32(0, p.rtt_min_ms);
    TEST_ASSERT_EQUAL_UINT32(0, p.rtt_max_ms);
    TEST_ASSERT_EQUAL_UINT32(2500, p.ack_max_ms);
    TEST_ASSERT_EQUAL_UINT32(0, take().ack_max_ms);
}

static void test_the_longest_step_starts_again_but_not_the_counters_one(void)
{
    iotc_stats_t s;

    connected();
    (void)take();
    pal.recv_cost_ms = 7;           /* reading takes 7 ms */
    fake_broker_pingresp(&pal);
    (void)step();
    pal.recv_cost_ms = 0;
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(7000, take().longest_step_us);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(0, take().longest_step_us);
    pal.recv_cost_ms = 3;           /* a shorter one: the longest since then */
    fake_broker_pingresp(&pal);
    (void)step();
    pal.recv_cost_ms = 0;
    TEST_ASSERT_EQUAL_UINT32(3000, take().longest_step_us);
    iotc_stats(&client, &s);
    TEST_ASSERT_EQUAL_UINT32(7000, s.longest_step_us);  /* EVT-8: from the start */
}

static void test_the_waits_hold_across_the_clocks_wrap(void)
{
    uint16_t packet_id;
    iotc_peaks_t p;

    start_ms = 0xFFFFFFFFU - 60000U - 99U;              /* PINGREQ goes 99 ms before it */
    setUp();
    connected();
    ping_answered_after(400);
    TEST_ASSERT_TRUE(pal.now_ms < 1000U);
    p = take();
    TEST_ASSERT_EQUAL_UINT32(400, p.rtt_min_ms);
    TEST_ASSERT_EQUAL_UINT32(400, p.rtt_max_ms);

    start_ms = 0xFFFFFFFFU - 99U;
    setUp();
    connected();
    packet_id = publish_qos1();
    pal.now_ms += 400U;
    fake_broker_puback(&pal, packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(400, take().ack_max_ms);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_each_attempt_that_fails_counts_its_reason);
    RUN_TEST(test_each_connection_that_ends_counts_its_reason);
    RUN_TEST(test_the_applications_disconnect_ends_only_what_is_there);
    RUN_TEST(test_a_message_counts_once_it_has_its_result);
    RUN_TEST(test_a_message_never_taken_isnt_counted);
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_refused_and_an_expired_message_are_not_published);
#endif
    RUN_TEST(test_the_shortest_and_the_longest_round_trip_are_kept);
    RUN_TEST(test_an_answer_to_no_ping_isnt_measured);
    RUN_TEST(test_a_ping_never_answered_isnt_measured);
    RUN_TEST(test_the_longest_wait_for_a_puback_is_kept);
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_refusal_is_an_answer_too);
#endif
    RUN_TEST(test_a_puback_that_never_comes_counts_as_the_wait_for_it);
    RUN_TEST(test_the_time_offline_isnt_a_wait_for_a_puback);
    RUN_TEST(test_what_comes_after_taking_belongs_to_the_next);
    RUN_TEST(test_the_longest_step_starts_again_but_not_the_counters_one);
    RUN_TEST(test_the_waits_hold_across_the_clocks_wrap);
    return UNITY_END();
}
