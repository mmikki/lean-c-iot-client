/* Losing and resuming (api-design.md, section 12, step 3c): the backoff's
 * reset after a stable connection (CONN-3), refusals and the refused delay
 * (CONN-9), the server's reasons (MQTT-1), QoS 1 publishes sent again and
 * subscriptions made again (MQTT-5, MQTT-6), and iotc_disconnect()
 * (CONN-6). */
#include <stdio.h>
#include <string.h>

#include "fixture.h"
#include "iotc_time.h"

static void persistent(void)
{
    cfg.clean_session = false;
    cfg.session_expiry_s = 3600;
}

/* The last log of event's field stable. */
static bool logged_stable(const char *event)
{
    int i = -1;
    int at;

    while ((at = fake_pal_find_log_from(&pal, event, i + 1)) >= 0) {
        i = at;
    }
    TEST_ASSERT_TRUE(i >= 0);
    return fake_pal_log_field(&pal, i, "stable")->v.b;
}

/* mqtt.resubscribed: how often it was logged, and the last one's subs and ms. */
static unsigned int resubscribed(uint32_t *subs, uint32_t *ms)
{
    unsigned int n = 0;
    int i = -1;
    int at;

    if (subs != NULL) {
        *subs = UINT32_MAX;   /* none logged */
        *ms = UINT32_MAX;
    }
    while ((at = fake_pal_find_log_from(&pal, "mqtt.resubscribed", i + 1)) >= 0) {
        i = at;
        n++;
    }
    if (n > 0U && subs != NULL) {
        *subs = fake_pal_log_field(&pal, i, "subs")->v.u32;
        *ms = fake_pal_log_field(&pal, i, "ms")->v.u32;
    }
    return n;
}

/* The random value the fake PAL gives next, as the core reads it. */
static uint32_t next_random(void)
{
    uint8_t b[4];
    uint32_t v;
    for (unsigned int i = 0; i < 4U; i++) {
        b[i] = (uint8_t)(pal.next_random + i);
    }
    memcpy(&v, b, sizeof(v));
    return v;
}

static uint32_t retry_in(void)
{
    return last_event(IOTC_EV_DISCONNECTED)->u.disconnected.retry_in_ms;
}

/* --- Backoff (CONN-3) ------------------------------------------------------- */

static void test_every_end_reports_the_reason_and_the_delay(void)
{
    const iotc_event_t *e;

    connected();
    lose();
    e = last_event(IOTC_EV_DISCONNECTED);
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_LOST, e->u.disconnected.reason);
    TEST_ASSERT_EQUAL_UINT32(client.deadline_ms - pal.now_ms, e->u.disconnected.retry_in_ms);
    TEST_ASSERT_EQUAL_UINT8(0, e->u.disconnected.server.code);
}

static void test_the_backoff_starts_again_after_a_stable_connection(void)
{
    uint32_t v;

    connected();
    for (int i = 0; i < 4; i++) {   /* the delay's limit grows to the maximum */
        lose();
        reconnect(false);
    }
    pal.now_ms += client.cfg.backoff.stable_ms;
    (void)settle();
    fake_broker_pingresp(&pal);   /* keep-alive's PINGREQs answered */
    v = next_random();
    lose();
    TEST_ASSERT_EQUAL_UINT32(v % (cfg.backoff.base_ms + 1U), retry_in());
    TEST_ASSERT_TRUE(logged_stable("conn.failed"));
}

static void pass(uint32_t ms)
{
    pal.now_ms += ms;
    (void)settle();
    if (client.mqtt.waitingForPingResp) {
        fake_broker_pingresp(&pal);
        (void)settle();
    }
}

/* Up for `days`, stepped once a day, its PINGREQs answered. */
static void stay_up(uint32_t days)
{
    for (uint32_t d = 0; d < days; d++) {
        pass(86400000U);
        TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    }
}

/* 60 days is past the 32-bit clock's 49.7, and lost within the first
 * seconds after a count of 24.8 days, 49.7 days or the wrap it is stable. */
static void test_a_connection_up_for_weeks_is_counted_whole_and_is_stable(void)
{
    static const uint32_t after_ms[] = { 0U, 2147483648U - 24U * 86400000U + 1U };
    static const uint32_t days[] = { 60U, 24U };
    iotc_stats_t stats;
    uint32_t total_s = 0;

    connected();
    for (size_t i = 0; i < 2U; i++) {
        stay_up(days[i]);
        pass(after_ms[i]);
        pass(1000U);
        total_s += days[i] * 86400U + after_ms[i] / 1000U + 1U;
        iotc_stats(&client, &stats);
        TEST_ASSERT_UINT32_WITHIN(1U, total_s, stats.connected_s);
        lose();
        TEST_ASSERT_TRUE(logged_stable("conn.failed"));
        TEST_ASSERT_EQUAL_UINT8(0, client.early_closes);
        iotc_stats(&client, &stats);
        TEST_ASSERT_UINT32_WITHIN(1U, total_s, stats.connected_s);
        sent_pos = pal.tx_len;   /* the PINGREQs */
        reconnect(false);
    }
    pal.now_ms += 1000U;   /* and a short one after it isn't */
    lose();
    TEST_ASSERT_FALSE(logged_stable("conn.failed"));
}

static uint32_t connected_s_at_end;

static void read_stats_at_end(void *ctx, const iotc_event_t *e)
{
    iotc_stats_t stats;

    on_event(ctx, e);
    if (e->type == IOTC_EV_DISCONNECTED) {
        iotc_stats(&client, &stats);
        connected_s_at_end = stats.connected_s;
    }
}

/* An application reads its counters when it hears of the end: the
 * connection counts once, not as ended and as still there. */
static void test_the_time_connected_is_right_when_the_end_is_reported(void)
{
    iotc_stats_t stats;

    connected_s_at_end = 0;
    cfg.on_event = read_stats_at_end;
    cfg.keep_alive_s = 0;
    connected();
    pal.now_ms += 100000U;
    lose();
    TEST_ASSERT_EQUAL_UINT32(100, connected_s_at_end);
    reconnect(false);
    pal.now_ms += 50000U;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_disconnect(&client));
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(150, connected_s_at_end);
    iotc_stats(&client, &stats);
    TEST_ASSERT_EQUAL_UINT32(150, stats.connected_s);
}

static void test_the_backoff_keeps_growing_without_a_stable_connection(void)
{
    uint32_t v;

    connected();
    for (int i = 0; i < 4; i++) {
        pal.now_ms += IOTC_EARLY_CLOSE_MS;   /* not an early close (R-17) */
        lose();
        reconnect(false);
    }
    pal.now_ms += IOTC_EARLY_CLOSE_MS;
    v = next_random();
    lose();
    TEST_ASSERT_EQUAL_UINT32(v % (cfg.backoff.max_ms + 1U), retry_in());
    TEST_ASSERT_FALSE(logged_stable("conn.failed"));
}

/* --- Refusals (CONN-9, MQTT-1) --------------------------------------------- */

static void test_a_refused_connect_waits_the_refused_delay(void)
{
    const iotc_event_t *e;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    pal.resolve_result = 0;
    pal.connect_result = 0;
    (void)settle();
    fake_broker_connack(&pal, false, FAKE_RC_NOT_AUTHORIZED, 0);
    (void)settle();

    e = last_event(IOTC_EV_DISCONNECTED);
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_CONNACK_REFUSED, e->u.disconnected.reason);
    TEST_ASSERT_EQUAL_UINT8(FAKE_RC_NOT_AUTHORIZED, e->u.disconnected.server.code);
    assert_refused_delay(e->u.disconnected.retry_in_ms, 1);
    TEST_ASSERT_EQUAL_UINT32(pal.now_ms + e->u.disconnected.retry_in_ms, client.deadline_ms);
}

static void test_a_busy_server_is_retried_with_the_normal_backoff(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    pal.resolve_result = 0;
    pal.connect_result = 0;
    (void)settle();
    fake_broker_connack(&pal, false, FAKE_RC_SERVER_UNAVAILABLE, 0);
    (void)settle();
    TEST_ASSERT_TRUE(retry_in() <= cfg.backoff.base_ms);
}

/* Every code a server may refuse with: the device's own fault waits the
 * refused delay, the server's state the normal backoff (CONN-9). Written
 * out, not derived from iotc_retry_helps(). */
typedef struct {
    uint8_t code;
    bool refused;
} code_case_t;

static void assert_waits(const code_case_t *k, const char *what)
{
    char label[48];

    (void)snprintf(label, sizeof(label), "%s 0x%02X", what, k->code);
    if (k->refused) {
        TEST_ASSERT_TRUE_MESSAGE(retry_in() >= IOTC_REFUSED_DELAY_MS / 2U && retry_in() <= IOTC_REFUSED_DELAY_MS, label);
    } else {
        TEST_ASSERT_TRUE_MESSAGE(retry_in() <= cfg.backoff.base_ms, label);
    }
}

static void test_each_connack_code_waits_as_its_cause_needs(void)
{
#if IOTC_MQTT_V311
    /* 3.1.1's return codes, raw. */
    static const code_case_t cases[] = {
        { 1, true },    /* unacceptable protocol version */
        { 2, true },    /* identifier rejected */
        { 3, false },   /* server unavailable */
        { 4, true },    /* bad user name or password */
        { 5, true },    /* not authorized */
    };
#else
    static const code_case_t cases[] = {
        { 0x80, false },  /* unspecified error */
        { 0x81, true },   /* malformed packet */
        { 0x82, true },   /* protocol error */
        { 0x83, true },   /* implementation specific error */
        { 0x84, true },   /* unsupported protocol version */
        { 0x85, true },   /* client identifier not valid */
        { 0x86, true },   /* bad user name or password */
        { 0x87, true },   /* not authorized */
        { 0x88, false },  /* server unavailable */
        { 0x89, false },  /* server busy */
        { 0x8A, true },   /* banned */
        { 0x8C, true },   /* bad authentication method */
        { 0x90, true },   /* topic name invalid */
        { 0x95, true },   /* packet too large */
        { 0x97, true },   /* quota exceeded */
        { 0x99, true },   /* payload format invalid */
        { 0x9A, true },   /* retain not supported */
        { 0x9B, true },   /* QoS not supported */
        { 0x9C, false },  /* use another server */
        { 0x9D, false },  /* server moved */
        { 0x9F, true },   /* connection rate exceeded */
    };
#endif

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        setUp();
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
        pal.resolve_result = 0;
        pal.connect_result = 0;
        (void)settle();
#if IOTC_MQTT_V311
        {
            const uint8_t connack[] = { 0x20, 0x02, 0x00, cases[i].code };
            fake_pal_server_sends(&pal, connack, sizeof(connack));
        }
#else
        fake_broker_connack(&pal, false, cases[i].code, 0);
#endif
        (void)settle();
        TEST_ASSERT_EQUAL_INT(IOTC_REASON_CONNACK_REFUSED, last_event(IOTC_EV_DISCONNECTED)->u.disconnected.reason);
        assert_waits(&cases[i], "CONNACK");
    }
}

#if !IOTC_MQTT_V311   /* MQTT 5 only: a 3.1.1 server just closes the connection */
/* 0x8E is what two devices with the same identity cause each other: each
 * waits the refused delay rather than taking the session back at once. */
static void test_each_disconnect_code_waits_as_its_cause_needs(void)
{
    static const code_case_t cases[] = {
        { 0x00, false },  /* normal disconnection */
        { 0x80, false },  /* unspecified error */
        { 0x81, true },   /* malformed packet */
        { 0x82, true },   /* protocol error */
        { 0x83, true },   /* implementation specific error */
        { 0x87, true },   /* not authorized */
        { 0x89, false },  /* server busy */
        { 0x8B, false },  /* server shutting down */
        { 0x8D, false },  /* keep alive timeout */
        { 0x8E, true },   /* session taken over */
        { 0x8F, true },   /* topic filter invalid */
        { 0x90, true },   /* topic name invalid */
        { 0x93, true },   /* receive maximum exceeded */
        { 0x94, true },   /* topic alias invalid */
        { 0x95, true },   /* packet too large */
        { 0x96, true },   /* message rate too high */
        { 0x97, true },   /* quota exceeded */
        { 0x98, false },  /* administrative action: a kick (api-design.md, 32.7) */
        { 0x99, true },   /* payload format invalid */
        { 0x9A, true },   /* retain not supported */
        { 0x9B, true },   /* QoS not supported */
        { 0x9C, false },  /* use another server */
        { 0x9D, false },  /* server moved */
        { 0x9E, true },   /* shared subscriptions not supported */
        { 0x9F, true },   /* connection rate exceeded: patches/coremqtt-5.0.2.patch (UP-10) */
        { 0xA0, true },   /* maximum connect time */
        { 0xA1, true },   /* subscription identifiers not supported */
        { 0xA2, true },   /* wildcard subscriptions not supported */
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        setUp();
        connected();
        fake_broker_disconnect(&pal, cases[i].code);
        (void)settle();
        TEST_ASSERT_EQUAL_UINT8(cases[i].code, last_event(IOTC_EV_DISCONNECTED)->u.disconnected.server.code);
        assert_waits(&cases[i], "DISCONNECT");
    }
}
#endif

#if !IOTC_MQTT_V311   /* MQTT 5 only */
static void test_a_refused_publish_is_reported_and_a_disconnect_after_it_waits(void)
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
    e = last_event(IOTC_EV_REFUSED);
    TEST_ASSERT_EQUAL_INT(IOTC_OP_PUBLISH, e->u.refused.operation);
    TEST_ASSERT_EQUAL_UINT8(0x87, e->u.refused.server.code);
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));   /* the server decides */
    TEST_ASSERT_EQUAL_STRING("publish", fake_pal_log_str(&pal, fake_pal_find_log(&pal, "mqtt.refused"), "operation"));

    pal.now_ms += 100U;
    lose();   /* as AWS IoT Core does after a refused publish */
    assert_refused_delay(retry_in(), 1);
}

static void test_a_refusal_long_ago_doesnt_slow_a_later_reconnect(void)
{
    fake_publish_t p;

    connected();
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    p = sent_publish();
    fake_broker_puback(&pal, p.packet_id, 0x87, NULL);
    (void)settle();
    pal.now_ms += client.cfg.backoff.stable_ms;
    (void)settle();
    fake_broker_pingresp(&pal);
    lose();
    TEST_ASSERT_TRUE(retry_in() <= cfg.backoff.base_ms);
}

static void test_a_refusal_a_month_ago_doesnt_either(void)
{
    fake_publish_t p;

    connected();
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    p = sent_publish();
    fake_broker_puback(&pal, p.packet_id, 0x87, NULL);
    (void)settle();
    for (int day = 0; day < 30; day++) {   /* over half of the 32-bit clock */
        pal.now_ms += 86400000U;
        (void)settle();
        fake_broker_pingresp(&pal);
        (void)settle();
    }
    lose();
    TEST_ASSERT_TRUE(retry_in() <= cfg.backoff.base_ms);
}
#endif

static void test_a_refused_subscription_is_reported_as_refused(void)
{
    iotc_sub_t s = sub_on("c2d/OTHER/#", 0);
    uint16_t packet_id;

    connected();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &s));
    (void)settle();
    packet_id = sent_sub(0x80, "c2d/OTHER/#");
    fake_broker_suback(&pal, packet_id, 0x87, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_OP_SUBSCRIBE, last_event(IOTC_EV_REFUSED)->u.refused.operation);
    TEST_ASSERT_EQUAL_STRING("subscribe", fake_pal_log_str(&pal, fake_pal_find_log(&pal, "mqtt.refused"), "operation"));
    lose();
    assert_refused_delay(retry_in(), 1);
}

#if !IOTC_MQTT_V311   /* MQTT 5 only */
static void test_the_servers_disconnect_reports_its_reason(void)
{
    static const uint8_t disconnect[] = {
        0xE0, 0x10, 0x87, 0x0E, 0x1F, 0x00, 0x0B, 'n', 'o', 't', ' ', 'a', 'l', 'l', 'o', 'w', 'e', 'd',
    };
    const iotc_event_t *e;

    connected();
    fake_pal_server_sends(&pal, disconnect, sizeof(disconnect));
    (void)settle();
    e = last_event(IOTC_EV_DISCONNECTED);
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_SERVER_DISCONNECT, e->u.disconnected.reason);
    TEST_ASSERT_EQUAL_UINT8(0x87, e->u.disconnected.server.code);
    TEST_ASSERT_EQUAL_UINT16(11, e->u.disconnected.server.string_len);
    TEST_ASSERT_EQUAL_MEMORY("not allowed", e->u.disconnected.server.string, 11);
    assert_refused_delay(e->u.disconnected.retry_in_ms, 1);
    TEST_ASSERT_EQUAL_UINT32(0x87, fake_pal_log_field(&pal, fake_pal_find_log(&pal, "conn.failed"), "reason_code")->v.u32);
}

/* CONN-11, cloud-interop.md question 6: a server can't move the device. A
 * Server Reference is said, without its text, and not followed: the next
 * attempt resolves the configured host, after the normal backoff. */
static void assert_not_followed(uint8_t code)
{
    int i = fake_pal_find_log(&pal, "mqtt.server_reference");

    TEST_ASSERT_TRUE(i >= 0);
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_WARN, pal.log[i < 0 ? 0 : i].e.level);
    TEST_ASSERT_EQUAL_UINT32(code, fake_pal_log_field(&pal, i, "reason_code")->v.u32);
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log_from(&pal, "mqtt.server_reference", i + 1));
    TEST_ASSERT_TRUE(retry_in() <= cfg.backoff.base_ms);   /* not a refusal */
    memset(pal.resolving, 0, sizeof(pal.resolving));
    pal.rx_closed = false;
    pal.now_ms = client.deadline_ms;
    (void)settle();
    TEST_ASSERT_EQUAL_STRING("broker.test", pal.resolving);
}

static void test_a_server_reference_in_a_disconnect_is_said_and_not_followed(void)
{
    /* Use another server, to "evil.example:8883", then a Reason String:
     * read past the reference. */
    static const uint8_t disconnect[] = {
        0xE0, 0x1D, 0x9C, 0x1B,
        0x1C, 0x00, 0x11, 'e', 'v', 'i', 'l', '.', 'e', 'x', 'a', 'm', 'p', 'l', 'e', ':', '8', '8', '8', '3',
        0x1F, 0x00, 0x04, 'm', 'o', 'v', 'e',
    };
    const iotc_event_t *e;

    connected();
    fake_pal_server_sends(&pal, disconnect, sizeof(disconnect));
    (void)settle();
    e = last_event(IOTC_EV_DISCONNECTED);
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_SERVER_DISCONNECT, e->u.disconnected.reason);
    TEST_ASSERT_EQUAL_UINT8(0x9C, e->u.disconnected.server.code);
    TEST_ASSERT_EQUAL_UINT16(4, e->u.disconnected.server.string_len);
    TEST_ASSERT_EQUAL_MEMORY("move", e->u.disconnected.server.string, 4);
    assert_not_followed(0x9C);
}

static void test_a_server_reference_in_a_connack_is_said_and_not_followed(void)
{
    /* Server moved, to "evil.example". */
    static const uint8_t connack[] = {
        0x20, 0x12, 0x00, 0x9D, 0x0F,
        0x1C, 0x00, 0x0C, 'e', 'v', 'i', 'l', '.', 'e', 'x', 'a', 'm', 'p', 'l', 'e',
    };

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    pal.resolve_result = 0;
    pal.connect_result = 0;
    (void)settle();
    fake_pal_server_sends(&pal, connack, sizeof(connack));
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_CONNACK_REFUSED, last_event(IOTC_EV_DISCONNECTED)->u.disconnected.reason);
    assert_not_followed(0x9D);
}

static void test_a_server_going_down_is_retried_with_the_normal_backoff(void)
{
    connected();
    fake_broker_disconnect(&pal, 0x8B);   /* server shutting down */
    (void)settle();
    TEST_ASSERT_EQUAL_UINT8(0x8B, last_event(IOTC_EV_DISCONNECTED)->u.disconnected.server.code);
    TEST_ASSERT_TRUE(retry_in() <= cfg.backoff.base_ms);
}
#endif

/* --- Refusals in a row (CONN-10) --------------------------------------------- */

/* The last conn.failed's refusals. */
static uint32_t last_refusals(void)
{
    int i = -1;
    int at;

    while ((at = fake_pal_find_log_from(&pal, "conn.failed", i + 1)) >= 0) {
        i = at;
    }
    TEST_ASSERT_TRUE(i >= 0);
    return fake_pal_log_field(&pal, i, "refusals")->v.u32;
}

/* The first attempt, refused at CONNACK: not authorized. */
static void refused_first(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    pal.resolve_result = 0;
    pal.connect_result = 0;
    (void)settle();
    fake_broker_connack(&pal, false, FAKE_RC_NOT_AUTHORIZED, 0);
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
}

/* After the delay, the next attempt, answered with this CONNACK code. */
static void next_attempt(uint8_t code)
{
    pal.rx_closed = false;
    pal.now_ms = client.deadline_ms;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_MQTT_CONNECTING, iotc_state(&client));
    fake_broker_connack(&pal, false, code, 0);
    (void)settle();
}

static void test_refusals_in_a_row_double_the_limit_up_to_the_largest(void)
{
    static const uint32_t limits[] = { 60000, 120000, 240000, 300000, 300000, 300000 };

    cfg.backoff.refused_ms = 60000;
    cfg.backoff.refused_max_ms = 300000;
    refused_first();
    for (unsigned int n = 1; n <= sizeof(limits) / sizeof(limits[0]); n++) {
        if (n > 1U) {
            next_attempt(FAKE_RC_NOT_AUTHORIZED);
        }
        TEST_ASSERT_EQUAL_UINT32(limits[n - 1U], refused_limit(n));
        assert_refused_delay(retry_in(), n);
        TEST_ASSERT_EQUAL_UINT32(n, last_refusals());
    }
}

static void test_without_a_random_number_the_refused_delay_is_its_limit(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    pal.random_fails = true;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    pal.resolve_result = 0;
    pal.connect_result = 0;
    (void)settle();
    fake_broker_connack(&pal, false, FAKE_RC_NOT_AUTHORIZED, 0);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(IOTC_REFUSED_DELAY_MS, retry_in());
    next_attempt(FAKE_RC_NOT_AUTHORIZED);
    TEST_ASSERT_EQUAL_UINT32(2U * IOTC_REFUSED_DELAY_MS, retry_in());
}

/* A connection that stays up stable_ms was accepted: the next refusal is
 * a first one again. */
static void test_a_stable_connection_ends_a_run_of_refusals(void)
{
    refused_first();
    next_attempt(FAKE_RC_NOT_AUTHORIZED);
    TEST_ASSERT_EQUAL_UINT32(2, last_refusals());

    next_attempt(FAKE_RC_SUCCESS);
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    pal.now_ms += client.cfg.backoff.stable_ms;
    lose();
    TEST_ASSERT_TRUE(retry_in() <= cfg.backoff.base_ms);
    TEST_ASSERT_EQUAL_UINT32(0, last_refusals());

    next_attempt(FAKE_RC_NOT_AUTHORIZED);
    assert_refused_delay(retry_in(), 1);
    TEST_ASSERT_EQUAL_UINT32(1, last_refusals());
}

/* One that doesn't last proves nothing: the run goes on. */
static void test_a_short_connection_keeps_the_run_of_refusals(void)
{
    refused_first();
    next_attempt(FAKE_RC_SUCCESS);
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    lose();
    TEST_ASSERT_EQUAL_UINT32(0, last_refusals());

    next_attempt(FAKE_RC_NOT_AUTHORIZED);
    assert_refused_delay(retry_in(), 2);
    TEST_ASSERT_EQUAL_UINT32(2, last_refusals());
}

/* Within a day, the largest limit not under the first; left out, 6 hours,
 * or the first limit if that is longer. */
#if !IOTC_MQTT_V311   /* MQTT 5 only */
/* A kick, as EMQX's REST API sends it, comes when the cloud changes the
 * device's authorization: often a hold or a release, after which the
 * device should be back at once. If the cloud deauthorized it, the
 * CONNACK that follows says so, and the refused delay starts there
 * (api-design.md, 32.7). */
static void test_a_kick_is_retried_and_a_refusal_after_it_waits(void)
{
    connected();
    pal.now_ms += client.cfg.backoff.stable_ms;
    (void)settle();
    fake_broker_pingresp(&pal);
    fake_broker_disconnect(&pal, 0x98);   /* administrative action */
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_SERVER_DISCONNECT, last_event(IOTC_EV_DISCONNECTED)->u.disconnected.reason);
    TEST_ASSERT_TRUE(retry_in() <= cfg.backoff.base_ms);

    next_attempt(FAKE_RC_NOT_AUTHORIZED);
    assert_refused_delay(retry_in(), 1);
    TEST_ASSERT_EQUAL_UINT32(1, last_refusals());
}
#endif

static void test_iotc_init_checks_the_refused_delays(void)
{
    static const struct {
        uint32_t refused_ms, refused_max_ms;
        iotc_status_t status;
        uint32_t want_max_ms;
    } cases[] = {
        { 0, 0, IOTC_OK, IOTC_REFUSED_MAX_MS },
        { 8U * 3600000U, 0, IOTC_OK, 8U * 3600000U },
        { 60000, 60000, IOTC_OK, 60000 },
        { 0, IOTC_REFUSED_CAP_MS, IOTC_OK, IOTC_REFUSED_CAP_MS },
        { 60000, 59999, IOTC_E_ARG, 0 },
        { 0, IOTC_REFUSED_DELAY_MS - 1U, IOTC_E_ARG, 0 },
        { 0, IOTC_REFUSED_CAP_MS + 1U, IOTC_E_ARG, 0 },
        { IOTC_REFUSED_CAP_MS + 1U, 0, IOTC_E_ARG, 0 },
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char label[32];

        setUp();
        (void)snprintf(label, sizeof(label), "case %u", (unsigned int)i);
        cfg.backoff.refused_ms = cases[i].refused_ms;
        cfg.backoff.refused_max_ms = cases[i].refused_max_ms;
        TEST_ASSERT_EQUAL_INT_MESSAGE(cases[i].status, iotc_init(&client, &cfg, &pal), label);
        if (cases[i].status == IOTC_OK) {
            TEST_ASSERT_EQUAL_UINT32_MESSAGE(cases[i].want_max_ms, client.cfg.backoff.refused_max_ms, label);
        }
    }
}

/* --- Early closes (R-17) ---------------------------------------------------- */

#if IOTC_MQTT_V311
/* The last conn.failed's detail. */
static const char *failed_detail(void)
{
    int i = -1;
    int at;

    while ((at = fake_pal_find_log_from(&pal, "conn.failed", i + 1)) >= 0) {
        i = at;
    }
    return fake_pal_log_str(&pal, i, "detail");
}

static void test_closed_soon_after_connack_again_and_again_waits_the_refused_delay(void)
{
    connected();
    for (int i = 1; i < IOTC_EARLY_CLOSES; i++) {
        lose();
        TEST_ASSERT_TRUE(retry_in() <= cfg.backoff.max_ms);
        TEST_ASSERT_EQUAL_STRING("mqtt", failed_detail());
        reconnect(false);
    }
    lose();   /* the last in a row: a refusal 3.1.1 can't name */
    assert_refused_delay(retry_in(), 1);
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_LOST, last_event(IOTC_EV_DISCONNECTED)->u.disconnected.reason);
    TEST_ASSERT_EQUAL_STRING("early_close", failed_detail());

    reconnect(false);   /* still closing early: the long delay again, a second refusal */
    lose();
    assert_refused_delay(retry_in(), 2);
}

static void test_a_connection_that_lasts_starts_the_count_again(void)
{
    connected();
    for (int i = 1; i < IOTC_EARLY_CLOSES; i++) {
        lose();
        reconnect(false);
    }
    pal.now_ms += IOTC_EARLY_CLOSE_MS;   /* this one lasted */
    lose();
    reconnect(false);
    for (int i = 1; i < IOTC_EARLY_CLOSES; i++) {
        lose();
        TEST_ASSERT_TRUE(retry_in() <= cfg.backoff.max_ms);
        reconnect(false);
    }
}

static void test_the_applications_disconnect_starts_the_count_again_and_failed_attempts_dont_count(void)
{
    connected();
    for (int i = 1; i < IOTC_EARLY_CLOSES; i++) {
        lose();
        reconnect(false);
    }
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_disconnect(&client));
    pal.now_ms += 2000U;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_IDLE, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT8(0, client.early_closes);

    /* A TCP attempt that fails between early closes neither counts nor
     * starts the count again: only connections do. */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    (void)settle();
    fake_broker_connack(&pal, false, FAKE_RC_SUCCESS, 0);
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    lose();
    pal.rx_closed = false;
    pal.connect_result = IOTC_PAL_ERROR;
    pal.now_ms = client.deadline_ms;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT8(1, client.early_closes);
}
#else
static void test_with_mqtt5_early_closes_keep_the_normal_backoff(void)
{
    connected();
    for (int i = 0; i < IOTC_EARLY_CLOSES + 1; i++) {   /* MQTT 5's server says why it closes */
        lose();
        TEST_ASSERT_TRUE(retry_in() <= cfg.backoff.max_ms);
        reconnect(false);
    }
    TEST_ASSERT_EQUAL_UINT8(0, client.early_closes);
}
#endif

/* --- Persistent sessions (MQTT-5, MQTT-6) --------------------------------- */

#if !IOTC_MQTT_V311
/* A server that takes less than coreMQTT's DISCONNECT, 3 bytes: up to 0.6.0 the
 * first connection after it failed (coreMQTT's MQTT_Disconnect() refused to
 * end the lost one). */
static void test_a_server_that_takes_almost_nothing_costs_no_later_connection(void)
{
    for (uint8_t max = 1; max <= 4U; max++) {
        const uint8_t limit[] = { 0x27, 0x00, 0x00, 0x00, max };   /* Maximum Packet Size */

        setUp();
        connected_with_limits(limit, sizeof(limit));
        lose();
        reconnect(false);   /* the next connection, which must succeed */
    }
}
#endif

static void test_a_resumed_session_resends_unacknowledged_publishes(void)
{
    uint32_t id = 0;
    fake_publish_t first;
    fake_publish_t again;

    persistent();
    connected();
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, &id));
    (void)settle();
    first = sent_publish();
    lose();
    TEST_ASSERT_EQUAL_UINT(0, count_events(IOTC_EV_PUBLISHED));   /* kept, not failed */

    reconnect(true);
    again = sent_publish();
    TEST_ASSERT_TRUE(again.dup);
    TEST_ASSERT_EQUAL_UINT16(first.packet_id, again.packet_id);
    TEST_ASSERT_EQUAL_STRING(first.topic, again.topic);
    TEST_ASSERT_EQUAL_UINT(first.payload_len, again.payload_len);

    fake_broker_puback(&pal, again.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(id, last_event(IOTC_EV_PUBLISHED)->u.published.id);
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_ACKNOWLEDGED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
    TEST_ASSERT_EQUAL_UINT8(0, client.qos1_reserved);
}

/* A QoS 1 publish with a one-letter payload, which tells the publishes apart. */
static void publish_letter(const char *letter)
{
    iotc_msg_t m = msg;

    m.qos = 1;
    m.payload = (const uint8_t *)letter;
    m.payload_len = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &m, NULL));
}

/* The next packet is that publish, sent again (dup) or not. */
static uint16_t sent_letter(char letter, bool dup)
{
    fake_publish_t p = sent_publish();

    TEST_ASSERT_EQUAL_UINT(1, p.payload_len);
    TEST_ASSERT_EQUAL_CHAR(letter, (char)p.payload[0]);
    TEST_ASSERT_EQUAL_INT(dup, p.dup);
    return p.packet_id;
}

/* b and c wait for their PUBACKs, and c has the slot before b's, which a
 * had. */
static void two_unacknowledged(void)
{
    uint16_t a;

    persistent();
    connected();
    publish_letter("a");
    publish_letter("b");
    (void)settle();
    a = sent_letter('a', false);
    (void)sent_letter('b', false);
    fake_broker_puback(&pal, a, 0, NULL);
    (void)settle();
    publish_letter("c");
    (void)settle();
    (void)sent_letter('c', false);
}

/* MQTT 5 and 3.1.1, MQTT-4.6.0-1. Over two losses: what was sent again
 * keeps its place. */
static void test_publishes_go_again_in_the_order_first_sent(void)
{
    two_unacknowledged();
    for (int i = 0; i < 2; i++) {
        lose();
        reconnect(true);
        (void)sent_letter('b', true);
        (void)sent_letter('c', true);
        TEST_ASSERT_TRUE(nothing_more_sent());
    }
}

static void test_publishes_go_again_in_the_order_first_sent_on_a_lost_session(void)
{
    two_unacknowledged();
    lose();
    reconnect(false);
    (void)sent_letter('b', false);
    (void)sent_letter('c', false);
    TEST_ASSERT_TRUE(nothing_more_sent());
}

static void publish_d_when_connected(void *ctx, const iotc_event_t *e)
{
    on_event(ctx, e);
    if (e->type == IOTC_EV_CONNECTED && e->u.connected.session_present) {
        publish_letter("d");
    }
}

/* The application publishes as soon as it is connected again. */
static void test_a_new_publish_waits_for_those_that_go_again(void)
{
    cfg.on_event = publish_d_when_connected;
    two_unacknowledged();
    lose();
    reconnect(true);
    (void)sent_letter('b', true);
    (void)sent_letter('c', true);
    (void)sent_letter('d', false);
    TEST_ASSERT_TRUE(nothing_more_sent());
}

static void test_a_lost_session_publishes_again_and_subscribes_again(void)
{
    iotc_sub_t s = sub_on("c2d/SX100-000300/#", 1);
    fake_publish_t again;
    uint16_t packet_id;
    unsigned int subscribed_events;

    persistent();
    connected();
    subscribed(&s);
    subscribed_events = count_events(IOTC_EV_SUBSCRIBED);
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    (void)sent_publish();
    lose();

    reconnect(false);   /* the server lost the session */
    again = sent_publish();
    TEST_ASSERT_FALSE(again.dup);   /* a new publish: at least once */
    packet_id = sent_sub(0x80, "c2d/SX100-000300/#");
    TEST_ASSERT_EQUAL_UINT(0, resubscribed(NULL, NULL));   /* not yet: a message to it would be lost */
    pal.now_ms += 40U;
    fake_broker_suback(&pal, packet_id, 1, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(subscribed_events, count_events(IOTC_EV_SUBSCRIBED));   /* the client's own business */
    {
        uint32_t subs;
        uint32_t ms;

        TEST_ASSERT_EQUAL_UINT(1, resubscribed(&subs, &ms));   /* but said once, in the log */
        TEST_ASSERT_EQUAL_UINT32(1, subs);
        TEST_ASSERT_EQUAL_UINT32(40, ms);   /* the time since the CONNACK */
    }

    fake_broker_publish(&pal, "c2d/SX100-000300/x", "{}", 2, 0, 0);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(1, n_rx);
}

static void test_a_resumed_session_keeps_its_subscriptions(void)
{
    iotc_sub_t s = sub_on("c2d/#", 0);

    persistent();
    connected();
    subscribed(&s);
    lose();
    reconnect(true);
    TEST_ASSERT_TRUE(nothing_more_sent());   /* nothing to subscribe again */
    TEST_ASSERT_EQUAL_UINT(0, resubscribed(NULL, NULL));
}

static void test_a_lost_session_without_subscriptions_says_nothing_of_them(void)
{
    connected();
    lose();
    reconnect(false);
    TEST_ASSERT_EQUAL_UINT(0, resubscribed(NULL, NULL));
}

static void test_lost_again_while_subscribing_again_says_it_only_when_done(void)
{
    iotc_sub_t s = sub_on("c2d/#", 0);
    uint16_t packet_id;
    uint32_t subs;
    uint32_t ms;

    connected();
    subscribed(&s);
    lose();
    reconnect(false);
    (void)sent_sub(0x80, "c2d/#");
    lose();   /* before its SUBACK */
    TEST_ASSERT_EQUAL_UINT(0, resubscribed(NULL, NULL));
    reconnect(false);
    packet_id = sent_sub(0x80, "c2d/#");
    fake_broker_suback(&pal, packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(1, resubscribed(&subs, &ms));
    TEST_ASSERT_EQUAL_UINT32(1, subs);
}

/* --- Clean sessions ----------------------------------------------------------- */

static void test_a_clean_session_fails_publishes_and_subscribes_again(void)
{
    iotc_sub_t s = sub_on("c2d/#", 0);
    uint16_t packet_id;

    connected();
    subscribed(&s);
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    (void)sent_publish();
    lose();
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_FAILED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_SESSION_LOST, last_event(IOTC_EV_PUBLISHED)->u.published.why);   /* it may have arrived */

    reconnect(false);
    packet_id = sent_sub(0x80, "c2d/#");
    TEST_ASSERT_TRUE(nothing_more_sent());
    fake_broker_suback(&pal, packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
}

static void test_subscribing_again_goes_as_places_allow(void)
{
    iotc_sub_t a = sub_on("c2d/a", 0);
    iotc_sub_t b = sub_on("c2d/b", 0);
    iotc_sub_t c = sub_on("c2d/c", 0);
    uint16_t first;
    uint16_t second;

    connected();
    subscribed(&a);
    subscribed(&b);
    subscribed(&c);
    lose();
    reconnect(false);
    first = sent_sub(0x80, "c2d/a");
    second = sent_sub(0x80, "c2d/b");
    TEST_ASSERT_TRUE(nothing_more_sent());   /* IOTC_SUB_IN_FLIGHT is 2 */
    fake_broker_suback(&pal, first, 0, NULL);
    (void)settle();
    {
        uint16_t third = sent_sub(0x80, "c2d/c");
        uint32_t subs;
        uint32_t ms;

        fake_broker_suback(&pal, third, 0, NULL);
        (void)settle();
        TEST_ASSERT_EQUAL_UINT(0, resubscribed(NULL, NULL));   /* b still unanswered */
        fake_broker_suback(&pal, second, 0, NULL);
        (void)settle();
        TEST_ASSERT_EQUAL_UINT(1, resubscribed(&subs, &ms));
        TEST_ASSERT_EQUAL_UINT32(3, subs);
    }
}

static void test_a_subscription_refused_when_made_again_is_reported(void)
{
    iotc_sub_t s = sub_on("c2d/#", 0);
    uint16_t packet_id;
    const iotc_event_t *e;

    connected();
    subscribed(&s);
    lose();
    reconnect(false);
    packet_id = sent_sub(0x80, "c2d/#");
    fake_broker_suback(&pal, packet_id, 0x87, NULL);
    (void)settle();
    e = last_event(IOTC_EV_SUBSCRIBED);
    TEST_ASSERT_EQUAL_PTR(&s, e->u.subscription.sub);
    TEST_ASSERT_FALSE(e->u.subscription.ok);
    TEST_ASSERT_EQUAL_INT(IOTC_OP_SUBSCRIBE, last_event(IOTC_EV_REFUSED)->u.refused.operation);
    {
        uint32_t subs;
        uint32_t ms;

        TEST_ASSERT_EQUAL_UINT(1, resubscribed(&subs, &ms));   /* done, none granted */
        TEST_ASSERT_EQUAL_UINT32(0, subs);
    }
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &s));   /* forgotten: may try again */
}

static void test_unsubscribing_while_subscribing_again_goes_on_with_the_rest(void)
{
    iotc_sub_t a = sub_on("c2d/a", 0);
    iotc_sub_t b = sub_on("c2d/b", 0);
    iotc_sub_t c = sub_on("c2d/c", 0);
    uint16_t pa;
    uint16_t pb;

    connected();
    subscribed(&a);
    subscribed(&b);
    subscribed(&c);
    lose();
    reconnect(false);
    pa = sent_sub(0x80, "c2d/a");
    pb = sent_sub(0x80, "c2d/b");
    fake_broker_suback(&pal, pa, 0x87, NULL);   /* a is refused and forgotten */
    fake_broker_suback(&pal, pb, 0, NULL);
    (void)settle();
    {
        uint16_t pc = sent_sub(0x80, "c2d/c");
        uint32_t subs;
        uint32_t ms;

        fake_broker_suback(&pal, pc, 0, NULL);
        (void)settle();
        TEST_ASSERT_EQUAL_UINT(1, resubscribed(&subs, &ms));
        TEST_ASSERT_EQUAL_UINT32(2, subs);
    }
}

#if !IOTC_MQTT_V311   /* MQTT 5 only */
static void test_a_subscription_too_large_for_the_new_server_is_dropped(void)
{
    iotc_sub_t a = sub_on("c2d/a", 0);
    iotc_sub_t b = sub_on("c2d/a-filter-longer-than-the-new-servers-limit/#", 0);
    iotc_sub_t c = sub_on("c2d/c", 0);
    const iotc_event_t *e;

    connected();
    subscribed(&a);
    subscribed(&b);
    subscribed(&c);
    lose();
    reconnect_max(false, 32);
    (void)sent_sub(0x80, "c2d/a");
    (void)sent_sub(0x80, "c2d/c");   /* the rest go on */
    e = last_event(IOTC_EV_SUBSCRIBED);
    TEST_ASSERT_EQUAL_PTR(&b, e->u.subscription.sub);
    TEST_ASSERT_FALSE(e->u.subscription.ok);
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_TOO_LARGE, e->u.subscription.why);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &b));   /* forgotten: not subscribed */
}

/* MQTT-11: a QoS 1 publish kept by a persistent session, over the limit
 * of the server it comes back to, says why it failed. */
static void test_a_kept_publish_over_the_new_servers_limit_fails_as_too_large(void)
{
    static uint8_t body[64];
    iotc_msg_t m = msg;
    uint32_t id = 0;

    persistent();
    connected();
    m.qos = 1;
    m.payload = body;
    m.payload_len = sizeof(body);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &m, &id));
    (void)settle();
    (void)sent_publish();
    lose();
    reconnect_max(true, 32);
    TEST_ASSERT_EQUAL_UINT32(id, last_event(IOTC_EV_PUBLISHED)->u.published.id);
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_FAILED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_TOO_LARGE, last_event(IOTC_EV_PUBLISHED)->u.published.why);
}

/* #7: a kept QoS 1 publish dropped at its resend, over the limit of the
 * server the session came back to, leaves no record behind in coreMQTT:
 * every QoS 1 slot can be used again on the same session. */
static void test_a_kept_publish_dropped_at_its_resend_frees_its_record(void)
{
    static uint8_t body[64];
    iotc_msg_t big = msg;
    uint32_t ids[IOTC_QOS1_SLOTS];

    persistent();
    connected();
    big.qos = 1;
    big.payload = body;
    big.payload_len = sizeof(body);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &big, NULL));
    (void)settle();
    (void)sent_publish();
    lose();
    reconnect_max(true, 32);   /* the session resumed: a resend, over the new limit */
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_TOO_LARGE, last_event(IOTC_EV_PUBLISHED)->u.published.why);
    lose();
    reconnect(true);   /* the same session, on a server that takes it all */
    n_events = 0;
    msg.qos = 1;
    for (size_t i = 0; i < IOTC_QOS1_SLOTS; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, &ids[i]));
    }
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(0, count_events(IOTC_EV_PUBLISHED));   /* none failed */
    for (size_t i = 0; i < IOTC_QOS1_SLOTS; i++) {
        TEST_ASSERT_EQUAL_UINT8(1, sent_publish().qos);
    }
}

/* Its slot is as new: the next publish in it goes once. */
static void test_a_publish_after_one_dropped_at_its_resend_goes_once(void)
{
    static uint8_t body[64];
    iotc_msg_t big = msg;

    persistent();
    connected();
    big.qos = 1;
    big.payload = body;
    big.payload_len = sizeof(body);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &big, NULL));
    (void)settle();
    (void)sent_publish();
    lose();
    reconnect_max(true, 64);   /* room for the small one below */
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_TOO_LARGE, last_event(IOTC_EV_PUBLISHED)->u.published.why);
    publish_letter("a");
    (void)settle();
    (void)step();
    (void)sent_letter('a', false);
    TEST_ASSERT_TRUE(nothing_more_sent());
}

/* #7: the same for a kept QoS 1 publish whose expiry ran out while the
 * connection was down. */
static void test_a_kept_publish_expired_at_its_resend_frees_its_record(void)
{
    static const iotc_props_t one_second = { .expiry_s = 1 };
    iotc_msg_t brief = msg;
    uint32_t ids[IOTC_QOS1_SLOTS];

    persistent();
    connected();
    brief.qos = 1;
    brief.props = &one_second;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &brief, NULL));
    (void)settle();
    (void)sent_publish();
    lose();
    pal.now_ms += 2000U;
    reconnect(true);   /* the session resumed, the publish expired */
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_EXPIRED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
    n_events = 0;
    msg.qos = 1;
    for (size_t i = 0; i < IOTC_QOS1_SLOTS; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, &ids[i]));
    }
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(0, count_events(IOTC_EV_PUBLISHED));   /* none failed */
    for (size_t i = 0; i < IOTC_QOS1_SLOTS; i++) {
        TEST_ASSERT_EQUAL_UINT8(1, sent_publish().qos);
    }
}

/* Down for weeks: what waited longer than its expiry doesn't look new when
 * the clock's half, 24.9 days, or the whole of it has passed. */
static void test_a_publish_kept_for_weeks_still_expires(void)
{
    static const iotc_props_t hour = { .expiry_s = 3600 }, year = { .expiry_s = 31536000 };
    static const uint32_t down_days[] = { 1U, 25U, 30U, 50U, 100U };
    iotc_msg_t kept = msg;

    persistent();
    connected();
    kept.qos = 1;
    for (size_t i = 0; i < sizeof(down_days) / sizeof(down_days[0]); i++) {
        kept.props = &hour;
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &kept, NULL));
        kept.props = &year;
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &kept, NULL));
        (void)settle();
        (void)sent_publish();
        (void)sent_publish();
        lose();
        n_events = 0;
        for (uint32_t d = 0; d < down_days[i]; d++) {
            pal.now_ms += 86400000U;
            iotc_session_age(&client);   /* as each step does, without its attempts to connect */
            client.now_ms = pal.now_ms;
        }
        iotc_session_age(&client);
        client.deadline_ms = pal.now_ms;
        reconnect(true);
        TEST_ASSERT_EQUAL_UINT(1, count_events(IOTC_EV_PUBLISHED));
        TEST_ASSERT_EQUAL_INT(IOTC_PUB_EXPIRED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
#if !IOTC_MQTT_V311
        {
            fake_publish_t p = sent_publish();

            TEST_ASSERT_TRUE(p.expiry_s <= 31536000 - (int64_t)down_days[i] * 86400);
            TEST_ASSERT_TRUE(p.expiry_s > 31536000 - (int64_t)down_days[i] * 86400 - 60);
            fake_broker_puback(&pal, p.packet_id, 0, NULL);
        }
#else
        fake_broker_puback(&pal, sent_publish().packet_id, 0, NULL);
#endif
        (void)settle();
        n_events = 0;
    }
}

#if !IOTC_MQTT_V311   /* MQTT 5 only: a server's limits in CONNACK (3.2.2.3) */
/* #7: the same for a kept QoS 1 publish the resumed session's server no
 * longer takes at QoS 1. */
static void test_a_kept_publish_refused_at_its_resend_frees_its_record(void)
{
    static const uint8_t max_qos_0[] = { 0x24, 0x00 };
    uint32_t ids[IOTC_QOS1_SLOTS];

    persistent();
    connected();
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    (void)sent_publish();
    lose();
    reconnect_with_limits(true, max_qos_0, sizeof(max_qos_0));
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_NOT_ALLOWED, last_event(IOTC_EV_PUBLISHED)->u.published.why);
    lose();
    reconnect(true);
    n_events = 0;
    for (size_t i = 0; i < IOTC_QOS1_SLOTS; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, &ids[i]));
    }
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(0, count_events(IOTC_EV_PUBLISHED));   /* none failed */
    for (size_t i = 0; i < IOTC_QOS1_SLOTS; i++) {
        TEST_ASSERT_EQUAL_UINT8(1, sent_publish().qos);
    }
}
#endif

static void test_a_subscription_dropped_unsent_ends_subscribing_again(void)
{
    iotc_sub_t b = sub_on("c2d/a-filter-longer-than-the-new-servers-limit/#", 0);
    uint32_t subs;
    uint32_t ms;

    connected();
    subscribed(&b);
    lose();
    reconnect_max(false, 32);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT(1, resubscribed(&subs, &ms));   /* with nothing left to answer */
    TEST_ASSERT_EQUAL_UINT32(0, subs);
}
#endif

static void test_a_subscribe_unanswered_when_lost_fails(void)
{
    iotc_sub_t s = sub_on("c2d/#", 0);
    const iotc_event_t *e;

    connected();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &s));
    (void)settle();
    (void)sent_sub(0x80, "c2d/#");
    lose();
    e = last_event(IOTC_EV_SUBSCRIBED);
    TEST_ASSERT_EQUAL_PTR(&s, e->u.subscription.sub);
    TEST_ASSERT_FALSE(e->u.subscription.ok);
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_DISCONNECTED, e->u.subscription.why);
    reconnect(false);
    TEST_ASSERT_TRUE(nothing_more_sent());   /* not made again */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &s));
}

/* Lost before UNSUBACK: ok says whether the subscription is gone. */
static void unsubscribe_then_lose(iotc_sub_t *s)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_unsubscribe(&client, s));
    (void)settle();
    (void)sent_sub(0xA0, s->filter);
    lose();
    TEST_ASSERT_EQUAL_PTR(s, last_event(IOTC_EV_UNSUBSCRIBED)->u.subscription.sub);
}

static void test_an_unanswered_unsubscribe_is_done_when_a_clean_session_is_lost(void)
{
    iotc_sub_t s = sub_on("c2d/#", 0);

    connected();
    subscribed(&s);
    unsubscribe_then_lose(&s);
    TEST_ASSERT_TRUE(last_event(IOTC_EV_UNSUBSCRIBED)->u.subscription.ok);
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_NONE, last_event(IOTC_EV_UNSUBSCRIBED)->u.subscription.why);
    reconnect(false);
    TEST_ASSERT_TRUE(nothing_more_sent());   /* not made again */
}

static void test_an_unanswered_unsubscribe_isnt_done_when_a_persistent_session_is_lost(void)
{
    iotc_sub_t s = sub_on("c2d/#", 0);

    persistent();
    connected();
    subscribed(&s);
    unsubscribe_then_lose(&s);
    TEST_ASSERT_FALSE(last_event(IOTC_EV_UNSUBSCRIBED)->u.subscription.ok);
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_DISCONNECTED, last_event(IOTC_EV_UNSUBSCRIBED)->u.subscription.why);
    reconnect(true);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_unsubscribe(&client, &s));   /* still subscribed */
}

/* --- What a failure logs (docs/log-events.md) ----------------------------- */

static const char *failed_field(const char *key)
{
    int i = -1;
    int at;

    while ((at = fake_pal_find_log_from(&pal, "conn.failed", i + 1)) >= 0) {
        i = at;
    }
    return fake_pal_log_str(&pal, i, key);
}

static void test_a_missing_suback_when_subscribing_again_is_a_suback_timeout(void)
{
    iotc_sub_t s = sub_on("c2d/#", 0);

    cfg.keep_alive_s = 0;
    connected();
    subscribed(&s);
    lose();
    reconnect(false);
    (void)sent_sub(0x80, "c2d/#");
    pal.now_ms += IOTC_ACK_TIMEOUT_MS;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_STRING("suback_timeout", failed_field("detail"));
}

static void test_a_missing_unsuback_is_an_unsuback_timeout(void)
{
    iotc_sub_t s = sub_on("c2d/#", 0);

    cfg.keep_alive_s = 0;
    connected();
    subscribed(&s);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_unsubscribe(&client, &s));
    (void)settle();
    pal.now_ms += IOTC_ACK_TIMEOUT_MS;
    (void)settle();
    TEST_ASSERT_EQUAL_STRING("unsuback_timeout", failed_field("detail"));
}

static void test_a_coremqtt_failure_logs_its_status(void)
{
    static const uint8_t reserved[] = { 0x00, 0x00 };   /* packet type 0 is reserved */

    connected();
    fake_pal_server_sends(&pal, reserved, sizeof(reserved));
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_STRING("lost", failed_field("reason"));
    TEST_ASSERT_EQUAL_STRING("mqtt", failed_field("detail"));
    TEST_ASSERT_EQUAL_STRING("MQTTBadResponse", failed_field("status"));
}

/* --- Disconnecting (CONN-6) ------------------------------------------------------ */

static void test_disconnect_sends_disconnect_and_stays_idle(void)
{
    fake_packet_t k;
    const iotc_event_t *e;
    iotc_stats_t stats;

    connected();
    pal.now_ms += 1500U;
    (void)settle();
    iotc_stats(&client, &stats);
    TEST_ASSERT_EQUAL_UINT32(1, stats.connected_s);   /* the connection now counts */
    pal.now_ms += 1000U;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_disconnect(&client));
    (void)settle();
    k = sent();
    TEST_ASSERT_EQUAL_HEX8(0xE0, k.type);
    TEST_ASSERT_TRUE(pal.closed);
    TEST_ASSERT_EQUAL_INT(IOTC_IDLE, iotc_state(&client));
    e = last_event(IOTC_EV_DISCONNECTED);
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_APP, e->u.disconnected.reason);
    TEST_ASSERT_EQUAL_UINT32(0, e->u.disconnected.retry_in_ms);
    TEST_ASSERT_TRUE(fake_pal_find_log(&pal, "conn.closed") >= 0);
    iotc_stats(&client, &stats);
    TEST_ASSERT_EQUAL_UINT32(2, stats.connected_s);
    TEST_ASSERT_EQUAL_UINT32(0, stats.connect_failures);

    pal.now_ms += 600000U;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_IDLE, iotc_state(&client));   /* never reconnects by itself */

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_MQTT_CONNECTING, iotc_state(&client));   /* at once */
}

static void test_disconnect_closes_after_its_limit_if_nothing_goes_out(void)
{
    connected();
    pal.send_blocked = true;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_disconnect(&client));
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_DISCONNECTING, iotc_state(&client));
    pal.now_ms += IOTC_DISCONNECT_TIMEOUT_MS - 1U;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_DISCONNECTING, iotc_state(&client));
    pal.now_ms += 1U;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_IDLE, iotc_state(&client));
    TEST_ASSERT_TRUE(pal.closed);
}

static void test_disconnect_during_backoff_stops_at_once(void)
{
    connected();
    lose();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_disconnect(&client));
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_IDLE, iotc_state(&client));
    pal.now_ms += cfg.backoff.max_ms;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_IDLE, iotc_state(&client));
}

static void test_a_long_connection_closed_by_the_app_was_stable(void)
{
    connected();
    pal.now_ms += client.cfg.backoff.stable_ms;
    (void)settle();
    fake_broker_pingresp(&pal);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_disconnect(&client));
    (void)settle();
    TEST_ASSERT_TRUE(logged_stable("conn.closed"));
}

static void test_disconnect_while_connecting_isnt_a_failure(void)
{
    iotc_stats_t stats;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    pal.resolve_result = 0;
    pal.connect_result = 0;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_MQTT_CONNECTING, iotc_state(&client));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_disconnect(&client));
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_IDLE, iotc_state(&client));
    TEST_ASSERT_TRUE(pal.closed);
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_APP, last_event(IOTC_EV_DISCONNECTED)->u.disconnected.reason);
    iotc_stats(&client, &stats);
    TEST_ASSERT_EQUAL_UINT32(0, stats.connect_failures);
}

static void test_disconnect_starts_the_backoff_again(void)
{
    connected();
    for (int i = 0; i < 4; i++) {
        lose();
        reconnect(false);
    }
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_disconnect(&client));
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    (void)settle();
    (void)sent();   /* CONNECT */
    fake_broker_connack(&pal, false, FAKE_RC_SERVER_UNAVAILABLE, 0);
    (void)settle();
    TEST_ASSERT_TRUE(retry_in() <= cfg.backoff.base_ms);
}

static void test_disconnect_fails_queued_publishes(void)
{
    uint32_t id = 0;

    connected();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, &id));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_disconnect(&client));
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(id, last_event(IOTC_EV_PUBLISHED)->u.published.id);
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_FAILED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_DISCONNECTED, last_event(IOTC_EV_PUBLISHED)->u.published.why);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_every_end_reports_the_reason_and_the_delay);
    RUN_TEST(test_the_backoff_starts_again_after_a_stable_connection);
    RUN_TEST(test_a_connection_up_for_weeks_is_counted_whole_and_is_stable);
    RUN_TEST(test_the_time_connected_is_right_when_the_end_is_reported);
    RUN_TEST(test_the_backoff_keeps_growing_without_a_stable_connection);
    RUN_TEST(test_a_refused_connect_waits_the_refused_delay);
    RUN_TEST(test_a_busy_server_is_retried_with_the_normal_backoff);
    RUN_TEST(test_refusals_in_a_row_double_the_limit_up_to_the_largest);
    RUN_TEST(test_without_a_random_number_the_refused_delay_is_its_limit);
    RUN_TEST(test_a_stable_connection_ends_a_run_of_refusals);
    RUN_TEST(test_a_short_connection_keeps_the_run_of_refusals);
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_kick_is_retried_and_a_refusal_after_it_waits);
#endif
    RUN_TEST(test_iotc_init_checks_the_refused_delays);
    RUN_TEST(test_each_connack_code_waits_as_its_cause_needs);
#if !IOTC_MQTT_V311
    RUN_TEST(test_each_disconnect_code_waits_as_its_cause_needs);
#endif
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_refused_publish_is_reported_and_a_disconnect_after_it_waits);
    RUN_TEST(test_a_refusal_long_ago_doesnt_slow_a_later_reconnect);
    RUN_TEST(test_a_refusal_a_month_ago_doesnt_either);
#endif
    RUN_TEST(test_a_refused_subscription_is_reported_as_refused);
#if !IOTC_MQTT_V311
    RUN_TEST(test_the_servers_disconnect_reports_its_reason);
    RUN_TEST(test_a_server_reference_in_a_disconnect_is_said_and_not_followed);
    RUN_TEST(test_a_server_reference_in_a_connack_is_said_and_not_followed);
    RUN_TEST(test_a_server_going_down_is_retried_with_the_normal_backoff);
#endif
#if IOTC_MQTT_V311
    RUN_TEST(test_closed_soon_after_connack_again_and_again_waits_the_refused_delay);
    RUN_TEST(test_a_connection_that_lasts_starts_the_count_again);
    RUN_TEST(test_the_applications_disconnect_starts_the_count_again_and_failed_attempts_dont_count);
#else
    RUN_TEST(test_with_mqtt5_early_closes_keep_the_normal_backoff);
#endif
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_server_that_takes_almost_nothing_costs_no_later_connection);
#endif
    RUN_TEST(test_a_resumed_session_resends_unacknowledged_publishes);
    RUN_TEST(test_publishes_go_again_in_the_order_first_sent);
    RUN_TEST(test_publishes_go_again_in_the_order_first_sent_on_a_lost_session);
    RUN_TEST(test_a_new_publish_waits_for_those_that_go_again);
    RUN_TEST(test_a_lost_session_publishes_again_and_subscribes_again);
    RUN_TEST(test_a_resumed_session_keeps_its_subscriptions);
    RUN_TEST(test_a_clean_session_fails_publishes_and_subscribes_again);
    RUN_TEST(test_subscribing_again_goes_as_places_allow);
    RUN_TEST(test_a_subscription_refused_when_made_again_is_reported);
    RUN_TEST(test_unsubscribing_while_subscribing_again_goes_on_with_the_rest);
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_subscription_too_large_for_the_new_server_is_dropped);
    RUN_TEST(test_a_kept_publish_over_the_new_servers_limit_fails_as_too_large);
    RUN_TEST(test_a_kept_publish_dropped_at_its_resend_frees_its_record);
    RUN_TEST(test_a_publish_after_one_dropped_at_its_resend_goes_once);
    RUN_TEST(test_a_kept_publish_expired_at_its_resend_frees_its_record);
    RUN_TEST(test_a_publish_kept_for_weeks_still_expires);
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_kept_publish_refused_at_its_resend_frees_its_record);
#endif
    RUN_TEST(test_a_subscription_dropped_unsent_ends_subscribing_again);
#endif
    RUN_TEST(test_a_subscribe_unanswered_when_lost_fails);
    RUN_TEST(test_an_unanswered_unsubscribe_is_done_when_a_clean_session_is_lost);
    RUN_TEST(test_an_unanswered_unsubscribe_isnt_done_when_a_persistent_session_is_lost);
    RUN_TEST(test_a_missing_suback_when_subscribing_again_is_a_suback_timeout);
    RUN_TEST(test_a_lost_session_without_subscriptions_says_nothing_of_them);
    RUN_TEST(test_lost_again_while_subscribing_again_says_it_only_when_done);
    RUN_TEST(test_a_missing_unsuback_is_an_unsuback_timeout);
    RUN_TEST(test_a_coremqtt_failure_logs_its_status);
    RUN_TEST(test_disconnect_sends_disconnect_and_stays_idle);
    RUN_TEST(test_disconnect_closes_after_its_limit_if_nothing_goes_out);
    RUN_TEST(test_disconnect_during_backoff_stops_at_once);
    RUN_TEST(test_a_long_connection_closed_by_the_app_was_stable);
    RUN_TEST(test_disconnect_while_connecting_isnt_a_failure);
    RUN_TEST(test_disconnect_starts_the_backoff_again);
    RUN_TEST(test_disconnect_fails_queued_publishes);
    return UNITY_END();
}
