/* Connecting, from idle to connected (api-design.md, section 12, step 3a):
 * every state, its time limit, CONNACK in pieces and refused, the events
 * (CONN-1, CONN-4, CONN-5, EVT-7), over the plain transport and the fake
 * broker. */
#include <string.h>

#include "fake_broker.h"
#include "fake_identity.h"
#include "fake_pal.h"
#include "iotc/iotc.h"
#include "unity.h"

#define START_MS 1000U
#define MAX_EVENTS 32

static iotc_pal_t pal;
static iotc_t client;
static iotc_config_t cfg;
static iotc_event_t events[MAX_EVENTS];
static unsigned int n_events;

static void on_event(void *ctx, const iotc_event_t *e)
{
    (void)ctx;
    if (n_events < MAX_EVENTS) {
        events[n_events++] = *e;
    }
}

void setUp(void)
{
    fake_pal_init(&pal);
    pal.now_ms = START_MS;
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
}

void tearDown(void) {}

/* One step at the fake clock's time; returns the next deadline. */
static uint32_t step(void)
{
    uint32_t next = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_step(&client, pal.now_ms, &next));
    return next;
}

/* Step until the client has nothing more to do now. */
static uint32_t settle(void)
{
    for (int i = 0; i < 20; i++) {
        uint32_t next = step();
        if (next != pal.now_ms) {
            return next;
        }
    }
    TEST_FAIL_MESSAGE("the client never settles");
    return 0;
}

static void start(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
}

/* Through resolving, TCP and the (plain) handshake, to waiting for CONNACK. */
static void to_mqtt_connecting(void)
{
    start();
    pal.resolve_result = 0;
    pal.connect_result = 0;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_MQTT_CONNECTING, iotc_state(&client));
}

static unsigned int count_events(iotc_event_type_t type)
{
    unsigned int n = 0;
    for (unsigned int i = 0; i < n_events; i++) {
        n += events[i].type == type ? 1U : 0U;
    }
    return n;
}

static const iotc_event_t *last_state_event(void)
{
    for (unsigned int i = n_events; i > 0U; i--) {
        if (events[i - 1U].type == IOTC_EV_STATE) {
            return &events[i - 1U];
        }
    }
    TEST_FAIL_MESSAGE("no state event");
    return NULL;
}

static uint32_t log_u32(int i, const char *key)
{
    const iotc_log_field_t *f = fake_pal_log_field(&pal, i, key);
    TEST_ASSERT_NOT_NULL_MESSAGE(f, key);
    return f != NULL ? f->v.u32 : 0U;
}

/* The client failed with this reason: it is in backoff, its socket is
 * closed, and the log says why. */
static void assert_failed(iotc_reason_t reason, const char *reason_name)
{
    int i = fake_pal_find_log(&pal, "conn.failed");

    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, last_state_event()->u.state.state);
    TEST_ASSERT_EQUAL_INT(reason, last_state_event()->u.state.reason);
    TEST_ASSERT_TRUE(i >= 0);
    TEST_ASSERT_EQUAL_STRING(reason_name, fake_pal_log_str(&pal, i, "reason"));
    TEST_ASSERT_EQUAL_INT(0, count_events(IOTC_EV_CONNECTED));
}

/* --- The way through ------------------------------------------------------- */

static void test_connects_through_every_state_in_order(void)
{
    static const iotc_conn_state_t expected[] = {
        IOTC_RESOLVING, IOTC_TCP_CONNECTING, IOTC_TLS_HANDSHAKE, IOTC_MQTT_CONNECTING, IOTC_CONNECTED,
    };
    fake_connect_t connect;
    iotc_stats_t stats;

    to_mqtt_connecting();
    TEST_ASSERT_EQUAL_STRING("broker.test", pal.resolving);
    TEST_ASSERT_EQUAL_UINT16(8883, pal.port);
    fake_broker_connack(&pal, false, FAKE_RC_SUCCESS, 0);
    (void)settle();

    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT(6, n_events);
    for (unsigned int i = 0; i < 5U; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_EV_STATE, events[i].type);
        TEST_ASSERT_EQUAL_INT(expected[i], events[i].u.state.state);
        TEST_ASSERT_EQUAL_INT(IOTC_REASON_NONE, events[i].u.state.reason);
    }
    TEST_ASSERT_EQUAL_INT(IOTC_EV_CONNECTED, events[5].type);
    TEST_ASSERT_FALSE(events[5].u.connected.session_present);

    TEST_ASSERT_TRUE(fake_broker_read_connect(&pal, &connect));
    TEST_ASSERT_EQUAL_UINT(pal.tx_len, connect.len);   /* CONNECT, and nothing else */
    TEST_ASSERT_EQUAL_UINT8(FAKE_VERSION, connect.version);
    TEST_ASSERT_TRUE(connect.clean_start);
    TEST_ASSERT_EQUAL_UINT16(60, connect.keep_alive_s);
    TEST_ASSERT_EQUAL_STRING("SX100-000300", connect.client_id);
    TEST_ASSERT_FALSE(connect.has_will);
#if !IOTC_MQTT_V311
    TEST_ASSERT_EQUAL_UINT32(IOTC_MQTT_BUFFER, connect.max_packet);   /* MQTT-8 */
#endif
    TEST_ASSERT_TRUE(connect.request_problem_info);
    TEST_ASSERT_FALSE(connect.has_session_expiry);

    iotc_stats(&client, &stats);
    TEST_ASSERT_EQUAL_UINT32(1, stats.connects);
    TEST_ASSERT_EQUAL_UINT32(0, stats.connect_failures);
}

static void test_reports_how_long_a_step_took(void)
{
    iotc_stats_t stats;

    to_mqtt_connecting();
    iotc_stats(&client, &stats);
    TEST_ASSERT_EQUAL_UINT32(0, stats.longest_step_us);   /* the fake clock stood still */

    pal.recv_cost_ms = 7;   /* the step reading CONNACK takes 7 ms */
    fake_broker_connack(&pal, false, FAKE_RC_SUCCESS, 0);
    (void)step();
    pal.recv_cost_ms = 0;
    (void)settle();

    iotc_stats(&client, &stats);
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT32(0, stats.last_step_us);
    TEST_ASSERT_TRUE(stats.longest_step_us >= 7000U);   /* CONNACK may come in more than one recv */
    TEST_ASSERT_EQUAL_UINT32(0, stats.longest_step_us % 1000U);
}

static void test_logs_each_state_and_the_connack(void)
{
    int i;

    to_mqtt_connecting();
    pal.now_ms += 40;
    fake_broker_connack(&pal, false, FAKE_RC_SUCCESS, 0);
    (void)settle();

    i = fake_pal_find_log(&pal, "conn.state");
    TEST_ASSERT_EQUAL_STRING("resolving", fake_pal_log_str(&pal, i, "state"));
    TEST_ASSERT_EQUAL_STRING("none", fake_pal_log_str(&pal, i, "reason"));
    TEST_ASSERT_TRUE(fake_pal_find_log(&pal, "dns.resolved") > i);
    TEST_ASSERT_TRUE(fake_pal_find_log(&pal, "tcp.connected") > i);
    i = fake_pal_find_log(&pal, "mqtt.connect_sent");
    TEST_ASSERT_EQUAL_UINT32(pal.tx_len, log_u32(i, "bytes"));
    i = fake_pal_find_log(&pal, "mqtt.connack");
    TEST_ASSERT_EQUAL_STRING("MQTTSuccess", fake_pal_log_str(&pal, i, "status"));
    TEST_ASSERT_EQUAL_UINT32(0, log_u32(i, "reason_code"));
    TEST_ASSERT_EQUAL_UINT32(40, log_u32(i, "ms"));
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log(&pal, "conn.failed"));
}

static void test_a_persistent_session_sends_its_expiry_and_reports_it_present(void)
{
    fake_connect_t connect;

    cfg.clean_session = false;
    cfg.session_expiry_s = 3600;
    to_mqtt_connecting();
    fake_broker_connack(&pal, true, FAKE_RC_SUCCESS, 0);
    (void)settle();

    TEST_ASSERT_TRUE(fake_broker_read_connect(&pal, &connect));
    TEST_ASSERT_FALSE(connect.clean_start);
#if IOTC_MQTT_V311
    TEST_ASSERT_FALSE(connect.has_session_expiry);   /* the server keeps it as long as it will */
#else
    TEST_ASSERT_TRUE(connect.has_session_expiry);
    TEST_ASSERT_EQUAL_UINT32(3600, connect.session_expiry_s);
#endif
    TEST_ASSERT_EQUAL_INT(IOTC_EV_CONNECTED, events[n_events - 1U].type);
    TEST_ASSERT_TRUE(events[n_events - 1U].u.connected.session_present);
}

#if !IOTC_MQTT_V311   /* MQTT 5 only */
static void test_reports_the_servers_maximum_packet_size(void)
{
    to_mqtt_connecting();
    fake_broker_connack(&pal, false, FAKE_RC_SUCCESS, 2048);
    (void)settle();

    TEST_ASSERT_EQUAL_INT(IOTC_EV_CONNECTED, events[n_events - 1U].type);
    TEST_ASSERT_EQUAL_UINT32(2048, events[n_events - 1U].u.connected.max_packet);
    TEST_ASSERT_EQUAL_UINT16(UINT16_MAX, events[n_events - 1U].u.connected.receive_max);   /* none set */
}
#endif

static void test_reads_a_connack_that_arrives_a_byte_at_a_time(void)
{
    uint8_t connack[16];
    size_t len = fake_broker_connack_bytes(connack, sizeof(connack), false, FAKE_RC_SUCCESS, 2048);

    to_mqtt_connecting();
    for (size_t i = 0; i < len; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_MQTT_CONNECTING, iotc_state(&client));
        fake_pal_server_sends(&pal, &connack[i], 1);
        pal.now_ms += 10;
        (void)settle();
    }
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT32(IOTC_MQTT_V311 ? FAKE_NO_MAX_PACKET : 2048U,
                             events[n_events - 1U].u.connected.max_packet);
}

static void test_a_packet_right_behind_connack_is_kept_for_the_session(void)
{
    iotc_stats_t stats;

    to_mqtt_connecting();
    fake_broker_connack(&pal, false, FAKE_RC_SUCCESS, 0);
    fake_broker_publish(&pal, "c2d/x", "{}", 2, 0, 0);   /* in the same read */
    (void)settle();

    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    iotc_stats(&client, &stats);
    TEST_ASSERT_EQUAL_UINT32(1, stats.received);   /* read after CONNACK, not lost in it */
}

static void test_connect_waits_for_a_socket_that_takes_nothing(void)
{
    fake_connect_t connect;

    start();
    pal.resolve_result = 0;
    pal.connect_result = 0;
    pal.send_blocked = true;
    (void)settle();

    TEST_ASSERT_EQUAL_INT(IOTC_MQTT_CONNECTING, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT(0, pal.tx_len);
    TEST_ASSERT_EQUAL_UINT(IOTC_WAIT_READ | IOTC_WAIT_WRITE, iotc_wait_for(&client));

    pal.send_blocked = false;
    (void)settle();
    TEST_ASSERT_TRUE(fake_broker_read_connect(&pal, &connect));
    TEST_ASSERT_EQUAL_UINT(IOTC_WAIT_READ, iotc_wait_for(&client));
}

/* --- What the loop waits for -------------------------------------------------- */

static void test_says_when_to_step_and_what_to_wait_for(void)
{
    uint32_t next;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    next = step();
    TEST_ASSERT_EQUAL_INT(IOTC_IDLE, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT32(START_MS + 60000U, next);   /* idle: the longest wait */
    TEST_ASSERT_EQUAL_UINT(0, iotc_wait_for(&client));

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    TEST_ASSERT_EQUAL_UINT(1, pal.wakes);
    TEST_ASSERT_EQUAL_UINT(0, pal.locks);
    TEST_ASSERT_EQUAL_UINT32(START_MS, step());   /* started: more to do at once */
    TEST_ASSERT_EQUAL_UINT32(START_MS + IOTC_RESOLVE_TIMEOUT_MS, step());
    TEST_ASSERT_EQUAL_INT(IOTC_RESOLVING, iotc_state(&client));

    pal.resolve_result = 0;
    TEST_ASSERT_EQUAL_UINT32(START_MS, step());
    TEST_ASSERT_EQUAL_INT(IOTC_TCP_CONNECTING, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT32(START_MS + IOTC_TCP_TIMEOUT_MS, step());
    TEST_ASSERT_EQUAL_UINT(IOTC_WAIT_WRITE, iotc_wait_for(&client));

    pal.connect_result = 0;
    TEST_ASSERT_EQUAL_UINT32(START_MS + IOTC_CONNACK_TIMEOUT_MS, settle());
    TEST_ASSERT_EQUAL_UINT(IOTC_WAIT_READ, iotc_wait_for(&client));
}

/* --- Time limits (CONN-4) ------------------------------------------------------ */

static void test_resolving_times_out_at_its_limit_and_not_before(void)
{
    start();
    (void)settle();
    pal.now_ms = START_MS + IOTC_RESOLVE_TIMEOUT_MS - 1U;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_RESOLVING, iotc_state(&client));
    pal.now_ms += 1U;
    (void)settle();
    assert_failed(IOTC_REASON_RESOLVE, "resolve");
    TEST_ASSERT_EQUAL_STRING("timeout", fake_pal_log_str(&pal, fake_pal_find_log(&pal, "conn.failed"), "detail"));
}

static void test_a_failed_lookup_fails_at_once(void)
{
    start();
    pal.resolve_result = IOTC_PAL_ERROR;
    (void)settle();
    assert_failed(IOTC_REASON_RESOLVE, "resolve");
}

static void test_tcp_connecting_times_out_at_its_limit(void)
{
    uint32_t entered;

    start();
    pal.resolve_result = 0;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_TCP_CONNECTING, iotc_state(&client));
    entered = pal.now_ms;
    pal.now_ms = entered + IOTC_TCP_TIMEOUT_MS - 1U;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_TCP_CONNECTING, iotc_state(&client));
    pal.now_ms += 1U;
    (void)settle();
    assert_failed(IOTC_REASON_TCP, "tcp");
    TEST_ASSERT_TRUE(pal.closed);
}

static void test_a_refused_tcp_connection_fails_at_once(void)
{
    start();
    pal.resolve_result = 0;
    pal.connect_result = IOTC_PAL_ERROR;
    (void)settle();
    assert_failed(IOTC_REASON_TCP, "tcp");
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR,
                          fake_pal_log_field(&pal, fake_pal_find_log(&pal, "conn.failed"), "error")->v.i32);
}

static void test_connack_times_out_at_its_limit(void)
{
    uint32_t entered;

    to_mqtt_connecting();
    entered = pal.now_ms;
    fake_pal_server_sends(&pal, "\x20\x03", 2);   /* half a CONNACK */
    pal.now_ms = entered + IOTC_CONNACK_TIMEOUT_MS - 1U;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_MQTT_CONNECTING, iotc_state(&client));
    pal.now_ms += 1U;
    (void)settle();
    assert_failed(IOTC_REASON_CONNACK_TIMEOUT, "connack_timeout");
    TEST_ASSERT_TRUE(pal.closed);
}

/* --- Refusals and broken connections ------------------------------------------ */

static void test_a_refused_connect_reports_its_reason_code(void)
{
    int i;
    iotc_stats_t stats;

    to_mqtt_connecting();
    fake_broker_connack(&pal, false, FAKE_RC_NOT_AUTHORIZED, 0);
    (void)settle();

    assert_failed(IOTC_REASON_CONNACK_REFUSED, "connack_refused");
    i = fake_pal_find_log(&pal, "mqtt.connack");
    TEST_ASSERT_EQUAL_UINT32(FAKE_RC_NOT_AUTHORIZED, log_u32(i, "reason_code"));
    TEST_ASSERT_EQUAL_STRING("MQTTServerRefused", fake_pal_log_str(&pal, i, "status"));
    TEST_ASSERT_TRUE(pal.closed);
    iotc_stats(&client, &stats);
    TEST_ASSERT_EQUAL_UINT32(1, stats.connect_failures);
}

#if IOTC_MQTT_V311
/* MQTT 3.1.1's return codes are 0 to 5: another is no refusal, and the
 * log has it as MQTT 5's "unspecified error". */
static void test_an_unknown_return_code_is_a_bad_response(void)
{
    static const uint8_t connack[] = { 0x20, 0x02, 0x00, 0x06 };
    int i;

    to_mqtt_connecting();
    fake_pal_server_sends(&pal, connack, sizeof(connack));
    (void)settle();

    i = fake_pal_find_log(&pal, "mqtt.connack");
    TEST_ASSERT_EQUAL_UINT32(0x80, log_u32(i, "reason_code"));
    TEST_ASSERT_EQUAL_STRING("MQTTBadResponse", fake_pal_log_str(&pal, i, "status"));
    TEST_ASSERT_TRUE(pal.closed);
}
#endif

static void test_a_connection_closed_before_connack_is_lost(void)
{
    to_mqtt_connecting();
    pal.rx_closed = true;
    (void)settle();
    assert_failed(IOTC_REASON_LOST, "lost");
}

static void test_another_packet_instead_of_connack_is_refused(void)
{
    static const uint8_t suback[] = { 0x90, 0x03, 0x00, 0x01, 0x00 };

    to_mqtt_connecting();
    fake_pal_server_sends(&pal, suback, sizeof(suback));
    (void)settle();
    assert_failed(IOTC_REASON_LOST, "lost");
}

static void test_a_session_present_on_a_clean_start_is_refused(void)
{
    to_mqtt_connecting();
    fake_broker_connack(&pal, true, FAKE_RC_SUCCESS, 0);   /* MQTT 5, 3.2.2.1.1 */
    (void)settle();
    assert_failed(IOTC_REASON_LOST, "lost");
}

static void test_a_connack_longer_than_allowed_is_refused(void)
{
    static const uint8_t huge[] = { 0x20, 0xFF, 0x01 };   /* 255 bytes to come */

    to_mqtt_connecting();
    fake_pal_server_sends(&pal, huge, sizeof(huge));
    (void)settle();
    assert_failed(IOTC_REASON_LOST, "lost");
}

/* --- Backoff (CONN-3) ---------------------------------------------------------- */

static void test_tries_again_after_the_backoff_and_connects(void)
{
    uint32_t delay;
    uint32_t next;
    int i;
    iotc_stats_t stats;

    start();
    pal.resolve_result = IOTC_PAL_ERROR;
    next = settle();
    i = fake_pal_find_log(&pal, "conn.failed");
    delay = log_u32(i, "delay_ms");
    TEST_ASSERT_TRUE(delay <= cfg.backoff.base_ms);   /* the first: up to the base */
    TEST_ASSERT_EQUAL_UINT32(pal.now_ms + delay, next);

    pal.resolve_result = 0;
    pal.connect_result = 0;
    if (delay > 0U) {
        pal.now_ms += delay - 1U;
        (void)settle();
        TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
        pal.now_ms += 1U;
    }
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_MQTT_CONNECTING, iotc_state(&client));
    fake_broker_connack(&pal, false, FAKE_RC_SUCCESS, 0);
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));

    iotc_stats(&client, &stats);
    TEST_ASSERT_EQUAL_UINT32(2, stats.connects);
    TEST_ASSERT_EQUAL_UINT32(1, stats.connect_failures);
}

static void test_backoff_delays_grow_to_the_maximum(void)
{
    uint32_t limit = cfg.backoff.base_ms;
    uint32_t longest = 0;

    start();
    pal.resolve_result = IOTC_PAL_ERROR;
    pal.next_random = 0xF0;   /* large random values */
    for (int n = 0; n < 6; n++) {
        uint32_t delay;
        pal.n_log = 0;
        (void)settle();
        delay = log_u32(fake_pal_find_log(&pal, "conn.failed"), "delay_ms");
        TEST_ASSERT_TRUE(delay <= limit);
        longest = delay > longest ? delay : longest;
        limit = limit * 2U > cfg.backoff.max_ms ? cfg.backoff.max_ms : limit * 2U;
        pal.now_ms += cfg.backoff.max_ms;
    }
    TEST_ASSERT_TRUE(longest > cfg.backoff.base_ms);   /* the limit grew */
}

/* A fleet's backoff after an outage is minutes: past 16 bits of ms. */
static void test_backoff_delays_reach_minutes(void)
{
    uint32_t longest = 0;

    cfg.backoff.max_ms = 3600000U;   /* an hour, the mqtt domain's largest */
    start();
    pal.resolve_result = IOTC_PAL_ERROR;
    pal.next_random = 0xF0;
    for (int n = 0; n < 16; n++) {
        uint32_t delay;
        pal.n_log = 0;
        (void)settle();
        delay = log_u32(fake_pal_find_log(&pal, "conn.failed"), "delay_ms");
        TEST_ASSERT_TRUE(delay <= cfg.backoff.max_ms);
        longest = delay > longest ? delay : longest;
        pal.now_ms += delay + 1U;
    }
    TEST_ASSERT_TRUE(longest > UINT16_MAX);
}

/* --- The clock's wrap, and determinism (EVT-7) ------------------------------ */

static void test_time_limits_hold_across_the_clocks_wrap(void)
{
    uint32_t entered = 0xFFFFFFFFU - 1000U;

    pal.now_ms = entered;
    start();
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_RESOLVING, iotc_state(&client));
    pal.now_ms = entered + IOTC_RESOLVE_TIMEOUT_MS - 1U;   /* past the wrap */
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_RESOLVING, iotc_state(&client));
    pal.now_ms += 1U;
    (void)settle();
    assert_failed(IOTC_REASON_RESOLVE, "resolve");
}

/* A script of inputs: times, results and the broker's bytes. */
static void run_script(void)
{
    start();
    pal.resolve_result = IOTC_PAL_ERROR;
    (void)settle();
    pal.now_ms += cfg.backoff.max_ms;
    pal.resolve_result = 0;
    pal.connect_result = 0;
    (void)settle();
    pal.now_ms += 25;
    fake_broker_connack(&pal, false, FAKE_RC_SUCCESS, 4096);
    (void)settle();
}

static void test_the_same_inputs_give_the_same_outputs(void)
{
    static iotc_pal_t first_pal;
    static iotc_event_t first_events[MAX_EVENTS];
    unsigned int first_n;

    run_script();
    first_pal = pal;
    memcpy(first_events, events, sizeof(events));
    first_n = n_events;

    setUp();
    run_script();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT(first_pal.tx_len, pal.tx_len);
    TEST_ASSERT_EQUAL_MEMORY(first_pal.tx, pal.tx, pal.tx_len);
    TEST_ASSERT_EQUAL_UINT(first_n, n_events);
    TEST_ASSERT_EQUAL_MEMORY(first_events, events, sizeof(events[0]) * n_events);
    TEST_ASSERT_EQUAL_UINT(first_pal.n_log, pal.n_log);
    for (unsigned int i = 0; i < pal.n_log; i++) {
        TEST_ASSERT_EQUAL_UINT16(first_pal.log[i].e.id, pal.log[i].e.id);
        TEST_ASSERT_EQUAL_UINT8(first_pal.log[i].e.n_fields, pal.log[i].e.n_fields);
        for (uint8_t f = 0; f < pal.log[i].e.n_fields; f++) {
            const iotc_log_field_t *a = &first_pal.log[i].fields[f];
            const iotc_log_field_t *b = &pal.log[i].fields[f];
            TEST_ASSERT_EQUAL_UINT8(a->key, b->key);
            if (a->type == IOTC_FIELD_STR) {
                TEST_ASSERT_EQUAL_STRING(first_pal.log[i].strs[f], pal.log[i].strs[f]);
            } else {
                TEST_ASSERT_EQUAL_UINT32(a->v.u32, b->v.u32);
            }
        }
    }
}

/* --- Arguments (API-3) --------------------------------------------------------- */

static void test_init_refuses_a_configuration_that_cant_work(void)
{
    uint32_t next;

    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_init(NULL, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_init(&client, NULL, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_init(&client, &cfg, NULL));
    cfg.host = "";
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_init(&client, &cfg, &pal));
    cfg.host = "broker.test";
    cfg.port = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_init(&client, &cfg, &pal));
    cfg.port = 8883;
    cfg.client_id = "";
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_init(&client, &cfg, &pal));
    cfg.client_id = "SX100-000300";
    cfg.backoff.max_ms = (uint32_t)INT32_MAX + 1U;   /* deadlines stay within 2^31 ms */
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_init(&client, &cfg, &pal));
    cfg.backoff.max_ms = 500;     /* below the base */
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_init(&client, &cfg, &pal));
    cfg.backoff.max_ms = 8000;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));

    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_connect(NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_step(NULL, 0, &next));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_step(&client, 0, NULL));
}

/* ID-10: without a client ID of its own, the device connects as its
 * IDevID's serial number. */
static void test_the_client_id_is_the_serial_number_by_default(void)
{
    fake_connect_t connect;

    cfg.client_id = NULL;
    to_mqtt_connecting();
    TEST_ASSERT_EQUAL_STRING(FAKE_IDENTITY_SERIAL, iotc_serial(&client));
    TEST_ASSERT_TRUE(fake_broker_read_connect(&pal, &connect));
    TEST_ASSERT_EQUAL_STRING(FAKE_IDENTITY_SERIAL, connect.client_id);
}

static void test_backoff_defaults_apply_when_left_zero(void)
{
    cfg.backoff.base_ms = 0;
    cfg.backoff.max_ms = 0;
    start();
    pal.resolve_result = IOTC_PAL_ERROR;
    pal.next_random = 0xF0;
    (void)settle();
    TEST_ASSERT_TRUE(log_u32(fake_pal_find_log(&pal, "conn.failed"), "delay_ms") <= IOTC_BACKOFF_BASE_MS);
}

/* --- The will (MQTT-9) ------------------------------------------------------- */

static const uint8_t OFFLINE[] = "offline";

static void test_the_will_goes_in_connect(void)
{
    static const iotc_will_t will = {
        "d2c/SX100-000300/status", OFFLINE, sizeof(OFFLINE) - 1U, 1, true,
    };
    fake_connect_t connect;

    cfg.will = &will;
    to_mqtt_connecting();
    TEST_ASSERT_TRUE(fake_broker_read_connect(&pal, &connect));
    TEST_ASSERT_EQUAL_UINT(pal.tx_len, connect.len);
    TEST_ASSERT_TRUE(connect.has_will);
    TEST_ASSERT_EQUAL_UINT8(1, connect.will_qos);
    TEST_ASSERT_TRUE(connect.will_retain);
    TEST_ASSERT_EQUAL_STRING("d2c/SX100-000300/status", connect.will_topic);
    TEST_ASSERT_EQUAL_UINT16(7, connect.will_payload_len);
    TEST_ASSERT_EQUAL_MEMORY("offline", connect.will_payload, 7);
    fake_broker_connack(&pal, false, FAKE_RC_SUCCESS, 0);
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
}

static void test_an_empty_will_payload_is_a_will(void)
{
    static const iotc_will_t will = { "d2c/SX100-000300/status", NULL, 0, 0, false };
    fake_connect_t connect;

    cfg.will = &will;
    to_mqtt_connecting();
    TEST_ASSERT_TRUE(fake_broker_read_connect(&pal, &connect));
    TEST_ASSERT_TRUE(connect.has_will);
    TEST_ASSERT_EQUAL_UINT8(0, connect.will_qos);
    TEST_ASSERT_FALSE(connect.will_retain);
    TEST_ASSERT_EQUAL_UINT16(0, connect.will_payload_len);
}

static void test_a_will_that_cant_be_sent_fails_at_init(void)
{
    static uint8_t big[IOTC_MQTT_BUFFER];
    const struct {
        iotc_will_t will;
        iotc_status_t status;
    } cases[] = {
        { { NULL, OFFLINE, 7, 0, false }, IOTC_E_ARG },
        { { "", OFFLINE, 7, 0, false }, IOTC_E_ARG },
        { { "d2c/+/status", OFFLINE, 7, 0, false }, IOTC_E_ARG },        /* a filter, not a topic */
        { { "d2c/x/status", OFFLINE, 7, 2, false }, IOTC_E_ARG },        /* QoS 2 */
        { { "d2c/x/status", NULL, 7, 0, false }, IOTC_E_ARG },
        { { "d2c/x/status", big, sizeof(big), 0, false }, IOTC_E_TOO_LARGE },   /* CONNECT over the buffer */
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        cfg.will = &cases[i].will;
        TEST_ASSERT_EQUAL_INT_MESSAGE(cases[i].status, iotc_init(&client, &cfg, &pal), "case");
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_connects_through_every_state_in_order);
    RUN_TEST(test_reports_how_long_a_step_took);
    RUN_TEST(test_logs_each_state_and_the_connack);
    RUN_TEST(test_a_persistent_session_sends_its_expiry_and_reports_it_present);
#if !IOTC_MQTT_V311
    RUN_TEST(test_reports_the_servers_maximum_packet_size);
#endif
    RUN_TEST(test_reads_a_connack_that_arrives_a_byte_at_a_time);
    RUN_TEST(test_a_packet_right_behind_connack_is_kept_for_the_session);
    RUN_TEST(test_connect_waits_for_a_socket_that_takes_nothing);
    RUN_TEST(test_says_when_to_step_and_what_to_wait_for);
    RUN_TEST(test_resolving_times_out_at_its_limit_and_not_before);
    RUN_TEST(test_a_failed_lookup_fails_at_once);
    RUN_TEST(test_tcp_connecting_times_out_at_its_limit);
    RUN_TEST(test_a_refused_tcp_connection_fails_at_once);
    RUN_TEST(test_connack_times_out_at_its_limit);
    RUN_TEST(test_a_refused_connect_reports_its_reason_code);
#if IOTC_MQTT_V311
    RUN_TEST(test_an_unknown_return_code_is_a_bad_response);
#endif
    RUN_TEST(test_a_connection_closed_before_connack_is_lost);
    RUN_TEST(test_another_packet_instead_of_connack_is_refused);
    RUN_TEST(test_a_session_present_on_a_clean_start_is_refused);
    RUN_TEST(test_the_will_goes_in_connect);
    RUN_TEST(test_an_empty_will_payload_is_a_will);
    RUN_TEST(test_a_will_that_cant_be_sent_fails_at_init);
    RUN_TEST(test_a_connack_longer_than_allowed_is_refused);
    RUN_TEST(test_tries_again_after_the_backoff_and_connects);
    RUN_TEST(test_backoff_delays_grow_to_the_maximum);
    RUN_TEST(test_backoff_delays_reach_minutes);
    RUN_TEST(test_time_limits_hold_across_the_clocks_wrap);
    RUN_TEST(test_the_same_inputs_give_the_same_outputs);
    RUN_TEST(test_init_refuses_a_configuration_that_cant_work);
    RUN_TEST(test_the_client_id_is_the_serial_number_by_default);
    RUN_TEST(test_backoff_defaults_apply_when_left_zero);
    return UNITY_END();
}
