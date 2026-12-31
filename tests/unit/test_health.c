/* The health report's module (HLT-2, HLT-4, HLT-5, HLT-7; api-design.md,
 * section 48): when a report goes, over whole days of the fake clock; what
 * becomes of one that doesn't arrive; its problems; and what it says. Each
 * report goes to a file, which check_health_reports.py checks against the
 * schema. */
#include <stdio.h>
#include <string.h>

#include "fixture.h"
#include "iotc/iotc_health.h"
#include "iotc/iotc_module.h"
#include "iotc_log_names.h"

#define HOUR_MS 3600000U
#define DAY_S 86400U
#define TOPIC "d2c/SX100-000300/health"

static iotc_health_t health;
static iotc_health_config_t hcfg;
static FILE *reports_file;

/* What the broker does, and what it saw. */
static struct {
    bool closes;            /* the connection, at each report */
    bool refuses;           /* each report, with a reason code */
    bool silent;            /* no PUBACK for a report */
    bool silent_to_data;    /* nor for the application's */
    bool session;           /* it keeps the session */
    unsigned int pings, reports, data, connects;
    uint32_t report_at;     /* the last one's time */
    uint32_t gap_min, gap_max;
    uint16_t packet_id;
    char last[IOTC_HEALTH_PAYLOAD_MAX + 1];
} broker;

/* The application's own messages, at QoS 1. */
static uint32_t data_every_ms;
static uint32_t data_next;

static void on_report(const fake_publish_t *p)
{
    uint32_t gap = pal.now_ms - broker.report_at;

    TEST_ASSERT_EQUAL_STRING(TOPIC, p->topic);
    TEST_ASSERT_EQUAL_UINT8(1, p->qos);
    TEST_ASSERT_FALSE_MESSAGE(p->dup, "an old report again");
    TEST_ASSERT_TRUE(p->payload_len <= IOTC_HEALTH_PAYLOAD_MAX);
    if (broker.reports != 0U) {
        broker.gap_min = gap < broker.gap_min ? gap : broker.gap_min;
        broker.gap_max = gap > broker.gap_max ? gap : broker.gap_max;
    }
    broker.reports++;
    broker.report_at = pal.now_ms;
    broker.packet_id = p->packet_id;
    memcpy(broker.last, p->payload, p->payload_len);
    broker.last[p->payload_len] = '\0';
    (void)fprintf(reports_file, "%s\n", broker.last);
}

static void answer(void)
{
    fake_packet_t k;
    fake_publish_t p;

    while (fake_broker_next(&pal, &sent_pos, &k)) {
        if (k.type == 0xC0U) {
            broker.pings++;
            fake_broker_pingresp(&pal);
        } else if (k.type == 0x10U) {
            broker.connects++;
            fake_broker_connack(&pal, broker.session, FAKE_RC_SUCCESS, 0);
        } else if (fake_broker_parse_publish(&k, &p)) {
            bool report = strcmp(p.topic, TOPIC) == 0;

            if (report) {
                on_report(&p);
            } else {
                broker.data++;
            }
            if (report && broker.closes) {
                pal.rx_closed = true;
            } else if (p.qos == 1U && !(report ? broker.silent : broker.silent_to_data)) {
                fake_broker_puback(&pal, p.packet_id, report && broker.refuses ? 0x87 : 0, NULL);
            }
        }
    }
}

/* The fake socket's buffers are finite: emptied when both sides are done. */
static void empty_buffers(void)
{
    if (iotc_state(&client) == IOTC_BACKOFF) {
        pal.rx_closed = false;
        pal.rx_len = 0;
        pal.rx_pos = 0;
        pal.tx_len = 0;
        sent_pos = 0;
    } else if (pal.rx_pos == pal.rx_len && sent_pos == pal.tx_len) {
        pal.rx_len = 0;
        pal.rx_pos = 0;
        pal.tx_len = 0;
        sent_pos = 0;
    }
}

static uint32_t settle_with_broker(void)
{
    for (int i = 0; i < 20; i++) {
        uint32_t next = settle();

        if (sent_pos == pal.tx_len && pal.rx_pos == pal.rx_len) {
            empty_buffers();
            return next;
        }
        answer();
        empty_buffers();
    }
    TEST_FAIL_MESSAGE("the broker and the client never settle");
    return 0;
}

static void run_ms(uint32_t ms)
{
    uint32_t left = ms;

    n_events = 0;
    for (;;) {
        uint32_t next = settle_with_broker();
        uint32_t wait = next - pal.now_ms;

        n_events = 0;
        if (data_every_ms != 0U && data_next - pal.now_ms < wait) {
            wait = data_next - pal.now_ms;
        }
        if (wait > left) {
            pal.now_ms += left;
            return;
        }
        pal.now_ms += wait;
        left -= wait;
        if (data_every_ms != 0U && pal.now_ms == data_next) {
            msg.qos = 1;
            TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
            data_next += data_every_ms;
        }
    }
}

static void run_s(uint32_t s)
{
    run_ms(1000U * s);
    (void)settle_with_broker();
}

static void attach_health(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_health_init(&health, &client, &hcfg));
}

static void forget_counts(void)
{
    broker.pings = 0;
    broker.reports = 0;
    broker.data = 0;
    broker.connects = 0;
    broker.gap_min = UINT32_MAX;
    broker.gap_max = 0;
}

/* Connected, with a keep-alive and the module as hcfg has it. */
static void begin(uint16_t keep_alive_s)
{
    memset(&broker, 0, sizeof(broker));
    forget_counts();
    data_every_ms = 0;
    cfg.keep_alive_s = keep_alive_s;
    after_init = attach_health;
    connected();
    pal.n_log = 0;
}

/* A new device, within a test: the fixture's, and the module's defaults. */
static void anew(void)
{
    tearDown();
    setUp();
    memset(&hcfg, 0, sizeof(hcfg));
}

/* Connected, and past the first report. */
static void begin_after_first(void)
{
    begin(300);
    run_s(60);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
    forget_counts();
}

static void assert_says(const char *part)
{
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(broker.last, part), broker.last);
}

static void assert_doesnt_say(const char *part)
{
    TEST_ASSERT_NULL_MESSAGE(strstr(broker.last, part), broker.last);
}

static void problem(const char *code, bool active)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_health_problem(&health, code, active));
}

/* The last event of this name's reason, or "" if none was logged. */
static const char *logged_why(const char *event)
{
    int last = -1;

    for (int i = fake_pal_find_log(&pal, event); i >= 0; i = fake_pal_find_log_from(&pal, event, i + 1)) {
        last = i;
    }
    return last < 0 ? "" : fake_pal_log_str(&pal, last, "health_why");
}

/* --- Regular reports (48.4) -------------------------------------------------- */

static void test_each_report_takes_a_pings_place_on_a_quiet_day(void)
{
    static const uint16_t keep_alives[] = { 60, 300, 1200, 3600 };

    for (size_t i = 0; i < sizeof(keep_alives) / sizeof(keep_alives[0]); i++) {
        uint32_t ka = keep_alives[i];

        begin((uint16_t)ka);
        run_s(DAY_S);
        TEST_ASSERT_UINT_WITHIN_MESSAGE(1, 24, broker.reports, "reports");
        TEST_ASSERT_UINT_WITHIN_MESSAGE(1, DAY_S / ka - 24U, broker.pings, "pings");
        TEST_ASSERT_TRUE_MESSAGE(broker.gap_min >= HOUR_MS - 500U * ka, "early");
        TEST_ASSERT_TRUE_MESSAGE(broker.gap_max <= HOUR_MS + 500U * ka, "late");
        TEST_ASSERT_EQUAL_UINT(0, broker.connects);
        anew();
    }
}

static void test_with_short_intervals_the_reports_are_the_pings(void)
{
    hcfg.interval_s = 300;
    begin(300);
    run_s(DAY_S);
    TEST_ASSERT_UINT_WITHIN(1, 288, broker.reports);
    TEST_ASSERT_TRUE(broker.pings <= 1U);
    anew();

    hcfg.interval_s = 300;
    begin(1200);            /* longer than the interval: at its time */
    run_s(DAY_S);
    TEST_ASSERT_UINT_WITHIN(1, 288, broker.reports);
    TEST_ASSERT_EQUAL_UINT(0, broker.pings);
    TEST_ASSERT_EQUAL_UINT32(300000, broker.gap_min);
    TEST_ASSERT_EQUAL_UINT32(300000, broker.gap_max);
}

static void test_without_pings_a_report_goes_at_its_time(void)
{
    begin(300);
    client.mqtt.keepAliveIntervalSec = 0;   /* as a server may say */
    run_s(DAY_S);
    TEST_ASSERT_UINT_WITHIN(1, 24, broker.reports);
    TEST_ASSERT_EQUAL_UINT(0, broker.pings);
    TEST_ASSERT_EQUAL_UINT32(HOUR_MS, broker.gap_min);
    TEST_ASSERT_EQUAL_UINT32(HOUR_MS, broker.gap_max);
}

static void test_a_due_report_follows_the_applications_message(void)
{
    begin(300);
    data_every_ms = 110000;
    data_next = pal.now_ms + data_every_ms;
    run_s(60);
    for (unsigned int i = 0; i < 24U; i++) {
        unsigned int before = broker.reports;

        while (broker.reports == before) {
            run_ms(1000);
        }
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(data_next - data_every_ms, broker.report_at, "not with a message");
    }
    TEST_ASSERT_TRUE(broker.gap_min >= HOUR_MS);
    TEST_ASSERT_TRUE(broker.gap_max <= HOUR_MS + 110000U + 60000U);   /* the first one's random minute */
    TEST_ASSERT_EQUAL_UINT(0, broker.pings);
}

/* Messages that keep the pings away, but don't come in time. */
static void test_a_due_report_waits_half_a_keep_alive_at_most(void)
{
    begin(300);
    data_every_ms = 290000;
    data_next = pal.now_ms + data_every_ms;
    run_s(3U * DAY_S);
    TEST_ASSERT_TRUE(broker.gap_max <= HOUR_MS + 150000U);
    TEST_ASSERT_TRUE(broker.gap_min >= HOUR_MS - 150000U);
}

/* --- After a start and a reconnection (48.4) ------------------------------------ */

/* Connected with nothing stepped since the CONNACK, and wait_ms the next
 * random wait. */
static uint32_t connack_wait_ms;

static void connack_and_random(void)
{
    pal.random[0] = (uint8_t)(connack_wait_ms >> 8);
    pal.random[1] = (uint8_t)connack_wait_ms;
    pal.random_len = 2;
    pal.random_pos = 0;
    plain_connack();
}

static void test_the_first_goes_within_a_random_minute(void)
{
    static const uint32_t waits[] = { 0, 1, 40000, 59999 };

    for (size_t i = 0; i < sizeof(waits) / sizeof(waits[0]); i++) {
        memset(&broker, 0, sizeof(broker));
        forget_counts();
        connack_wait_ms = waits[i];
        cfg.keep_alive_s = 300;
        after_init = attach_health;
        connect_with(connack_and_random);
        if (waits[i] != 0U) {
            run_ms(waits[i] - 1U);
            (void)settle_with_broker();
            TEST_ASSERT_EQUAL_UINT(0, broker.reports);
            run_ms(1);
        }
        (void)settle_with_broker();
        TEST_ASSERT_EQUAL_UINT(1, broker.reports);
        TEST_ASSERT_EQUAL_UINT32(start_ms + waits[i], broker.report_at);
        anew();
    }
}

static void test_without_random_bytes_the_first_goes_at_once(void)
{
    begin(300);
    TEST_ASSERT_EQUAL_UINT(0, broker.reports);
    health.telling = false;   /* as after a reconnection */
    pal.random_fails = true;
    run_ms(0);
    (void)settle_with_broker();
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
}

static void test_a_reconnection_alone_sends_nothing(void)
{
    begin_after_first();
    run_s(600);
    for (int i = 0; i < 3; i++) {
        pal.rx_closed = true;
        run_s(300);
    }
    TEST_ASSERT_EQUAL_UINT(3, broker.connects);
    TEST_ASSERT_EQUAL_UINT(0, broker.reports);
    run_s(3600);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);   /* when it was due anyway */
}

/* The server is away: attempts to connect fail. */
static void outage(uint32_t s)
{
    pal.rx_closed = true;
    pal.connect_result = IOTC_PAL_ERROR;
    for (; s > DAY_S; s -= DAY_S) {
        run_s(DAY_S);
    }
    run_s(s);
    pal.connect_result = 0;
}

static uint32_t until_connected(void)
{
    while (broker.connects == 0U) {
        run_ms(100);
    }
    return pal.now_ms;
}

static void test_after_an_outage_the_due_report_waits_a_random_time(void)
{
    uint32_t connected_at;

    begin_after_first();
    outage(DAY_S);
    TEST_ASSERT_EQUAL_UINT(0, broker.reports);
    connected_at = until_connected();
    run_ms(100);
    TEST_ASSERT_EQUAL_UINT(0, broker.reports);
    run_s(61);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
    TEST_ASSERT_TRUE(broker.report_at - connected_at <= 60000U);
}

/* Due a short while: it doesn't wait for a ping after its random time. */
static void test_after_a_short_outage_too(void)
{
    uint32_t connected_at;

    begin_after_first();
    run_s(3300);
    outage(300);
    TEST_ASSERT_EQUAL_UINT(0, broker.reports);
    connected_at = until_connected();
    TEST_ASSERT_TRUE(health.since_ms > HOUR_MS && health.since_ms < HOUR_MS + 90000U);
    run_s(61);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
    TEST_ASSERT_TRUE(broker.report_at - connected_at <= 60000U);
}

static void offline_and_due(uint32_t s)
{
    begin_after_first();
    outage(s);
    run_s(180);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
}

static void test_a_month_offline_doesnt_hide_that_a_report_is_due(void)
{
    offline_and_due(30U * DAY_S);       /* past 24.8 days, where a time looks as if it were ahead */
    anew();
    offline_and_due(4294967U + 600U);   /* the clock has gone round: 10 minutes ago, it seems */
}

static void test_the_uptime_is_right_over_the_clocks_wrap(void)
{
    start_ms = UINT32_MAX - 5000U;
    pal.now_ms = start_ms;
    begin(300);
    for (int d = 0; d < 60; d++) {
        run_s(DAY_S);
    }
    TEST_ASSERT_UINT_WITHIN(3, 60U * 24U, broker.reports);
    problem("late", true);
    run_ms(0);
    (void)settle_with_broker();
    if (broker.report_at != pal.now_ms) {
        run_s(300);
    }
    {
        char uptime[40];

        (void)snprintf(uptime, sizeof(uptime), "\"uptime_s\":%u,",
                       60U * DAY_S + (unsigned int)((broker.report_at - (start_ms + 60U * DAY_S * 1000U)) / 1000U));
        assert_says(uptime);
    }
}

/* --- Problems (48.5) --------------------------------------------------------------- */

static void test_a_problem_is_told_at_once(void)
{
    unsigned int wakes;

    begin_after_first();
    run_ms(630500);         /* between two pings */
    wakes = pal.wakes;
    problem("sensor_read", true);
    TEST_ASSERT_EQUAL_UINT(wakes + 1U, pal.wakes);
    (void)settle_with_broker();
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
    assert_says("\"problems\":[{\"code\":\"sensor_read\",\"since_s\":0}]");
    if (IOTC_LOG_ON(IOTC_LOG_DEBUG)) {
        TEST_ASSERT_EQUAL_STRING("problem", logged_why("health.sent"));
    }

    wakes = pal.wakes;
    problem("sensor_read", true);       /* again: counted, not sent */
    TEST_ASSERT_EQUAL_UINT(wakes, pal.wakes);
    run_s(599);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
    problem("sensor_read", false);
    run_s(2);
    TEST_ASSERT_EQUAL_UINT(2, broker.reports);   /* 10 minutes after the first */
    assert_says("\"problems\":[{\"code\":\"sensor_read\",\"since_s\":600,\"count\":2,\"ended_s\":1}]");
    run_s(3700);
    TEST_ASSERT_EQUAL_UINT(3, broker.reports);
    assert_says("\"problems\":[]");
}

static void test_a_problem_soon_after_a_report_waits_five_minutes(void)
{
    begin_after_first();
    run_s(60);
    problem("sensor_read", true);
    run_s(30);
    problem("sensor_read", false);      /* over before anyone was told */
    TEST_ASSERT_EQUAL_UINT(0, broker.reports);
    run_s(240);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
    assert_says("\"code\":\"sensor_read\",\"since_s\":");
    assert_says("\"ended_s\":");
}

static void test_one_that_comes_and_goes_costs_little(void)
{
    begin_after_first();
    for (unsigned int i = 0; i < DAY_S / 10U; i++) {
        problem("loose_contact", (i & 1U) == 0U);
        run_s(10);
    }
    TEST_ASSERT_TRUE_MESSAGE(broker.reports <= 27U, "too many");
    TEST_ASSERT_TRUE_MESSAGE(broker.reports >= 24U, "too few");
    TEST_ASSERT_TRUE(broker.gap_max <= HOUR_MS + 150000U);
    assert_says("\"code\":\"loose_contact\"");
    TEST_ASSERT_EQUAL_UINT32(HOUR_MS, health.problem_wait_ms);

    /* Calm again: the next problem is told at once. */
    run_s(3U * 3700U);
    TEST_ASSERT_EQUAL_UINT32(300000, health.problem_wait_ms);
    assert_says("\"problems\":[]");
}

static void test_a_change_while_the_report_is_on_its_way_is_told_too(void)
{
    begin_after_first();
    run_s(600);
    broker.silent = true;
    problem("a", true);
    problem("b", true);
    (void)settle_with_broker();
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
    problem("a", false);                /* after the report was written */
    (void)settle_with_broker();
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);   /* one at a time */
    broker.silent = false;
    fake_broker_puback(&pal, broker.packet_id, 0, NULL);
    run_s(601);
    TEST_ASSERT_EQUAL_UINT(2, broker.reports);
    assert_says("{\"code\":\"a\",\"since_s\":600,\"ended_s\":600}");
    assert_says("{\"code\":\"b\",\"since_s\":600}");
    run_s(3700);
    assert_doesnt_say("\"code\":\"a\"");
    assert_says("\"code\":\"b\"");
}

/* As another task's call can: once the step has given the problems their
 * times, and before it writes the report. */
static void change_within_the_step(void)
{
    if (iotc_module_may_tell(&client)) {
        problem("a", false);
        problem("b", true);
    }
}

static void begin_with_a_problem(void)
{
    attach_health();
    problem("a", true);
    pal.on_random = change_within_the_step;
    pal.random_fails = true;            /* the first report goes at once */
}

static void test_a_change_just_before_the_report_is_written_is_told_as_now(void)
{
    memset(&broker, 0, sizeof(broker));
    forget_counts();
    cfg.keep_alive_s = 300;
    after_init = begin_with_a_problem;
    connected();
    (void)settle_with_broker();
    pal.on_random = NULL;
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
    assert_says("\"ended_s\":0}");
    assert_says("{\"code\":\"b\",\"since_s\":0}");
    run_s(3700);
    TEST_ASSERT_EQUAL_UINT(2, broker.reports);
    assert_doesnt_say("\"code\":\"a\"");
    assert_doesnt_say("\"since_s\":0");      /* it has got its time since */
}

static void test_problems_have_eight_places(void)
{
    static const char *const codes[] = { "p1", "p2", "p3", "p4", "p5", "p6", "p7", "p8" };

    begin_after_first();
    for (size_t i = 0; i < 8U; i++) {
        problem(codes[i], true);
    }
    TEST_ASSERT_EQUAL_INT(IOTC_E_FULL, iotc_health_problem(&health, "p9", true));
    problem("p9", false);               /* it never began: nothing */
    problem("p1", true);                /* there already: its place */
    problem("p3", false);
    problem("p9", true);                /* in the place of one that has ended */
    TEST_ASSERT_EQUAL_INT(IOTC_E_FULL, iotc_health_problem(&health, "p3", true));
    run_s(300);
    assert_says("{\"code\":\"p1\",\"since_s\":240,\"count\":2}");
    assert_says("\"code\":\"p9\"");
    assert_doesnt_say("\"code\":\"p3\"");
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_health_problem(&health, NULL, true));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_health_problem(&health, "Not a code", true));
}

static void test_of_two_ended_problems_the_first_gives_its_place(void)
{
    static const char *const codes[] = { "p1", "p2", "p3", "p4", "p5", "p6", "p7", "p8" };

    begin_after_first();
    for (size_t i = 0; i < 8U; i++) {
        problem(codes[i], true);
    }
    problem("p3", false);
    problem("p5", false);
    problem("p9", true);
    run_s(300);
    assert_says("\"code\":\"p9\"");
    assert_doesnt_say("\"code\":\"p3\"");
    assert_says("\"code\":\"p5\"");        /* its end is still told */
}

static void test_a_free_place_is_taken_before_an_ended_problems(void)
{
    begin_after_first();
    problem("first", true);
    problem("first", false);
    problem("second", true);
    run_s(300);
    assert_says("\"code\":\"first\"");
    assert_says("\"code\":\"second\"");
}

/* --- Reports that don't arrive (48.6) ------------------------------------------------ */

#if !IOTC_MQTT_V311   /* PUBACK has a reason code */
static void test_a_refused_report_is_tried_ever_more_rarely(void)
{
    begin(300);
    broker.refuses = true;
    run_s(DAY_S);
    TEST_ASSERT_UINT_WITHIN(1, 8, broker.reports);   /* 5, 10, 20 ... minutes */
    TEST_ASSERT_EQUAL_UINT(0, broker.connects);
    TEST_ASSERT_EQUAL_STRING("refused", logged_why("health.failed"));
    forget_counts();
    run_s(4U * DAY_S);
    TEST_ASSERT_UINT_WITHIN(1, 4, broker.reports);   /* once a day, no less */

    broker.refuses = false;
    run_s(DAY_S);
    forget_counts();
    run_s(DAY_S);
    TEST_ASSERT_UINT_WITHIN(1, 24, broker.reports);
}
#endif

static void ends_the_connection_at_each_report(bool session)
{
    cfg.clean_session = !session;
    cfg.backoff.max_ms = 60000;
    begin(300);
    broker.session = session;
    broker.closes = true;
    run_s(DAY_S);
    TEST_ASSERT_UINT_WITHIN(1, 8, broker.reports);
    TEST_ASSERT_EQUAL_UINT(broker.reports, broker.connects);
    TEST_ASSERT_EQUAL_STRING("unanswered", logged_why("health.failed"));
    forget_counts();
    run_s(DAY_S);
    TEST_ASSERT_TRUE(broker.reports <= 2U);
}

static void test_a_server_that_ends_the_connection_at_each_report(void)
{
    ends_the_connection_at_each_report(false);
}

static void test_and_one_that_keeps_the_session_too(void)
{
    ends_the_connection_at_each_report(true);
}

static void test_what_didnt_arrive_is_in_the_next(void)
{
    begin_after_first();
    run_s(600);
    broker.silent = true;               /* the PUBACK never comes: the connection ends after 30 s */
    problem("short", true);
    problem("short", false);
    client.peaks.rtt_min_ms = 40;
    client.peaks.rtt_max_ms = 900;
    client.peaks.ack_max_ms = 1200;
    client.peaks.longest_step_us = 5000;
    run_s(5);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
    assert_says("\"rtt_min_ms\":40,\"rtt_max_ms\":900,\"ack_max_ms\":1200,\"longest_step_us\":5000");
    run_s(200);
    TEST_ASSERT_EQUAL_UINT(1, broker.connects);
    broker.silent = false;
    client.peaks.rtt_min_ms = 60;
    client.peaks.rtt_max_ms = 70;
    client.peaks.longest_step_us = 9000;
    run_s(200);
    TEST_ASSERT_EQUAL_UINT(2, broker.reports);
    assert_says("\"rtt_min_ms\":40,\"rtt_max_ms\":900,\"ack_max_ms\":30000,\"longest_step_us\":9000");
    assert_says("\"code\":\"short\"");
    if (IOTC_LOG_ON(IOTC_LOG_DEBUG)) {
        TEST_ASSERT_EQUAL_STRING("again", logged_why("health.sent"));
    }
    run_s(3700);                        /* that one arrived: all from the start */
    assert_doesnt_say("\"code\":\"short\"");
    assert_doesnt_say("\"rtt_max_ms\":900");
    TEST_ASSERT_EQUAL_UINT32(0, health.failed_wait_ms);
}

static void test_the_connection_breaks_as_the_report_is_sent(void)
{
    begin_after_first();
    run_s(600);
    pal.send_closed = true;
    problem("a", true);
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_FALSE(health.in_flight);
    pal.send_closed = false;
    pal.tx_len = 0;                     /* what went nowhere */
    sent_pos = 0;
    forget_counts();
    run_s(400);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
    assert_says("\"code\":\"a\"");
}

static void test_without_room_the_applications_messages_go_first(void)
{
    begin_after_first();
    run_s(600);
    broker.silent_to_data = true;
    msg.qos = 1;
    for (unsigned int i = 0; i < IOTC_QOS1_SLOTS; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    }
    (void)settle();
    /* The modules' own place is taken too. */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_publish(&client, &health.m, &msg, NULL));
    problem("a", true);
    run_s(10);
    TEST_ASSERT_EQUAL_UINT(IOTC_QOS1_PLACES, broker.data);
    TEST_ASSERT_EQUAL_UINT(0, broker.reports);
    TEST_ASSERT_EQUAL_UINT8(IOTC_QOS1_PLACES, client.qos1_reserved);
    fake_broker_puback(&pal, 2, 0, NULL);   /* the first report's packet ID was 1 */
    run_s(2);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
    assert_says("\"code\":\"a\",\"since_s\":1");
    if (IOTC_LOG_ON(IOTC_LOG_DEBUG)) {
        TEST_ASSERT_EQUAL_STRING("problem", logged_why("health.sent"));
    }
}

/* The application's messages may wait for weeks while the device is held
 * (REG-8). The report has a place of its own. */
static void test_the_applications_messages_leave_room_for_a_report(void)
{
    begin_after_first();
    run_s(600);
    broker.silent_to_data = true;
    msg.qos = 1;
    for (unsigned int i = 0; i < IOTC_QOS1_SLOTS; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    }
    problem("a", true);
    run_s(10);
    TEST_ASSERT_EQUAL_UINT(IOTC_QOS1_SLOTS, broker.data);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
}

#if !IOTC_MQTT_V311   /* MQTT 5's CONNACK only */
static void test_a_server_without_qos_1_gets_none(void)
{
    static const uint8_t limits[] = { 0x24, 0x00 };

    memset(&broker, 0, sizeof(broker));
    forget_counts();
    cfg.keep_alive_s = 300;
    after_init = attach_health;
    connected_with_limits(limits, sizeof(limits));
    run_s(7200);
    TEST_ASSERT_EQUAL_UINT(0, broker.reports);
    TEST_ASSERT_EQUAL_STRING("no_qos1", logged_why("health.failed"));
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log_from(&pal, "health.failed", fake_pal_find_log(&pal, "health.failed") + 1));
    pal.rx_closed = true;               /* the next server takes it */
    run_s(120);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
}

static void test_a_server_with_small_packets_gets_none(void)
{
    static const uint8_t limits[] = { 0x27, 0x00, 0x00, 0x00, 0x80 };

    memset(&broker, 0, sizeof(broker));
    forget_counts();
    cfg.keep_alive_s = 300;
    after_init = attach_health;
    connected_with_limits(limits, sizeof(limits));
    run_s(120);
    TEST_ASSERT_EQUAL_UINT(0, broker.reports);
    TEST_ASSERT_EQUAL_STRING("too_large", logged_why("health.failed"));
    TEST_ASSERT_EQUAL_UINT32(300000, health.failed_wait_ms);
    TEST_ASSERT_FALSE(health.in_flight);
    TEST_ASSERT_EQUAL_UINT8(0, client.qos1_reserved);
}
#endif

/* --- Who may tell (REG-8, REG-13) ------------------------------------------------------ */

static iotc_module_t gate;

static void attach_with_gate(void)
{
    attach_health();
    memset(&gate, 0, sizeof(gate));
    gate.name = "gate";
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_attach(&client, &gate));
    iotc_module_gate(&client, &gate, false);
}

static void test_a_device_tells_once_its_registration_is_answered(void)
{
    memset(&broker, 0, sizeof(broker));
    forget_counts();
    cfg.keep_alive_s = 300;
    after_init = attach_with_gate;
    connected();
    run_s(7200);
    TEST_ASSERT_EQUAL_UINT(0, broker.reports);          /* no answer yet */
    iotc_module_hold(&client, &gate, true);
    run_s(61);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);          /* on hold */
    problem("a", true);
    run_s(300);
    TEST_ASSERT_EQUAL_UINT(2, broker.reports);
    iotc_module_hold(&client, &gate, false);            /* refused */
    run_s(7200);
    TEST_ASSERT_EQUAL_UINT(2, broker.reports);
    iotc_module_gate(&client, &gate, true);             /* stored */
    run_s(61);
    TEST_ASSERT_EQUAL_UINT(3, broker.reports);
}

/* --- What it says (48.8) ----------------------------------------------------------------- */

static iotc_status_t write_boiler(iotc_json_writer_t *w, void *ctx)
{
    iotc_json_i32(w, "outdoor_c", *(const int32_t *)ctx);
    return IOTC_OK;
}

static iotc_status_t write_nothing(iotc_json_writer_t *w, void *ctx)
{
    (void)w;
    (void)ctx;
    return IOTC_OK;
}

static iotc_status_t write_and_fail(iotc_json_writer_t *w, void *ctx)
{
    (void)ctx;
    iotc_json_u32(w, "half", 1);
    return IOTC_E_STATE;
}

static iotc_status_t write_unclosed(iotc_json_writer_t *w, void *ctx)
{
    (void)ctx;
    iotc_json_obj(w, "open");
    iotc_json_u32(w, "n", 1);
    return IOTC_OK;
}

static iotc_status_t write_one_too_many(iotc_json_writer_t *w, void *ctx)
{
    (void)ctx;
    iotc_json_u32(w, "n", 1);
    iotc_json_end(w);
    return IOTC_OK;
}

/* As many bytes as *ctx, in one member. */
static iotc_status_t write_bytes(iotc_json_writer_t *w, void *ctx)
{
    static char text[1300];

    memset(text, 'x', sizeof(text));
    iotc_json_strn(w, "x", text, *(const size_t *)ctx);
    return IOTC_OK;
}

static iotc_status_t write_memory(iotc_json_writer_t *w)
{
    iotc_json_u32(w, "free_memory_min", 41200);
    return IOTC_OK;
}

static unsigned int count_left_out(const char *part)
{
    unsigned int n = 0;

    for (int i = fake_pal_find_log(&pal, "health.left_out"); i >= 0;
         i = fake_pal_find_log_from(&pal, "health.left_out", i + 1)) {
        n += strcmp(fake_pal_log_str(&pal, i, "section"), part) == 0 ? 1U : 0U;
    }
    return n;
}

static void test_the_first_report_as_a_whole(void)
{
    static int32_t outdoor = -12;
    static const iotc_health_section_t sections[] = { { "boiler", write_boiler, &outdoor } };

    hcfg.sections = sections;
    hcfg.n_sections = 1;
    pal.random_fails = true;            /* at once */
    pal.health = write_memory;
    begin(300);
    (void)settle_with_broker();
    TEST_ASSERT_EQUAL_STRING("{\"v\":1,\"uptime_s\":0,\"interval_s\":3600,\"client\":{\"connects\":1,"
                             "\"connect_failures\":0,\"ended\":{},\"connected_s\":0,\"published\":0,"
                             "\"not_published\":0,\"received\":0,\"dropped\":0,\"gated\":0,\"longest_step_us\":0},"
                             "\"problems\":[],\"platform\":{\"free_memory_min\":41200},\"boiler\":{\"outdoor_c\":-12}}",
                             broker.last);
}

static void test_the_work_is_added_up_and_only_said_when_given(void)
{
    begin_after_first();
    assert_doesnt_say("\"app\"");
    iotc_health_work(&health, 0, 0);
    run_s(3700);
    assert_says("\"app\":{\"expected\":0,\"done\":0}");
    iotc_health_work(&health, 60, 59);
    iotc_health_work(&health, 1, 0);
    run_s(3700);
    assert_says("\"app\":{\"expected\":61,\"done\":59}");
}

static void test_ended_has_the_logs_reasons(void)
{
    char expected[40];

    begin_after_first();
    for (uint32_t i = 1; i < IOTC_REASONS; i++) {
        client.stats.ended[i] += i;
        client.stats.connects += i;
    }
    run_s(3700);
    for (uint32_t i = 1; i < IOTC_REASONS; i++) {
        (void)snprintf(expected, sizeof(expected), "\"%s\":%u", iotc_log_value_name(IOTC_KEY_REASON, i), (unsigned int)i);
        assert_says(expected);
    }
}

static void test_a_part_that_fails_is_left_out_whole(void)
{
    static int32_t outdoor = 3;
    static const iotc_health_section_t sections[] = {
        { "nothing", write_nothing, NULL }, { "fails", write_and_fail, NULL },
        { "unclosed", write_unclosed, NULL }, { "too_many", write_one_too_many, NULL },
        { "boiler", write_boiler, &outdoor },
    };

    hcfg.sections = sections;
    hcfg.n_sections = 5;
    begin(300);
    run_s(60);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
    assert_says("\"problems\":[],\"boiler\":{\"outdoor_c\":3}}");
    TEST_ASSERT_EQUAL_UINT(0, count_left_out("nothing"));
    TEST_ASSERT_EQUAL_UINT(1, count_left_out("fails"));
    TEST_ASSERT_EQUAL_UINT(1, count_left_out("unclosed"));
    TEST_ASSERT_EQUAL_UINT(1, count_left_out("too_many"));
}

/* Each size of a section, over the edge: the report always goes, whole. */
static void test_a_part_that_doesnt_fit_is_left_out_whole(void)
{
    static size_t size;
    static int32_t outdoor = 3;
    static const iotc_health_section_t sections[] = { { "big", write_bytes, &size }, { "boiler", write_boiler, &outdoor } };
    size_t fits = 0;

    hcfg.sections = sections;
    hcfg.n_sections = 2;
    for (size = 850; size < 1000U; size++) {
        bool big;

        begin(300);
        run_s(60);
        TEST_ASSERT_EQUAL_UINT(1, broker.reports);
        big = strstr(broker.last, "\"big\"") != NULL;
        TEST_ASSERT_EQUAL_CHAR('}', broker.last[strlen(broker.last) - 1U]);
        TEST_ASSERT_EQUAL_UINT(big ? 0 : 1, count_left_out("big"));
        if (big) {
            TEST_ASSERT_EQUAL_UINT(fits, size == 850U ? 0U : size - 1U);   /* none before was left out */
            fits = size;
        } else {
            assert_says("\"boiler\"");  /* the next is tried */
        }
        anew();
        hcfg.sections = sections;
        hcfg.n_sections = 2;
    }
    TEST_ASSERT_TRUE(fits > 850U && fits < 999U);
}

static void test_with_everything_at_its_longest_a_report_still_goes(void)
{
    static const char *const codes[8] = {
        "a2345678901234567890123456789012", "b2345678901234567890123456789012", "c2345678901234567890123456789012",
        "d2345678901234567890123456789012", "e2345678901234567890123456789012", "f2345678901234567890123456789012",
        "g2345678901234567890123456789012", "h2345678901234567890123456789012" };
    iotc_stats_t before;
    size_t told = 0;

    hcfg.interval_s = IOTC_HEALTH_INTERVAL_MAX_S;
    pal.health = write_memory;
    begin_after_first();
    run_s(600);
    before = client.stats;
    memset(&client.stats, 0xFF, sizeof(client.stats));
    memset(&client.peaks, 0xFF, sizeof(client.peaks));
    client.stats.connected_s = UINT32_MAX - 1000U;      /* the connection now is added */
    health.uptime_s = UINT32_MAX - 10U;
    iotc_health_work(&health, UINT32_MAX, UINT32_MAX);
    for (size_t i = 0; i < 8U; i++) {
        problem(codes[i], true);
    }
    for (size_t i = 0; i < IOTC_HEALTH_PROBLEMS; i++) {
        health.problems[i].begun = false;
        health.problems[i].since_s = 0;
        health.problems[i].count = UINT32_MAX;
    }
    (void)settle_with_broker();
    client.stats = before;
    client.stats.published++;           /* the report */
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
    for (size_t i = 0; i < 8U; i++) {
        told += strstr(broker.last, codes[i]) != NULL ? 1U : 0U;
        TEST_ASSERT_EQUAL(strstr(broker.last, codes[i]) != NULL, health.problems[i].told);
    }
    TEST_ASSERT_TRUE_MESSAGE(told >= 3U && told < 8U, "what doesn't fit is left out, and no more");
    TEST_ASSERT_EQUAL_UINT(1, count_left_out("problems"));
    assert_says("\"platform\":");       /* smaller than a problem: it still fitted */
    /* The parts that must be there, alone: within the smallest
     * IOTC_HEALTH_PAYLOAD_MAX that iotc_health.h takes. */
    TEST_ASSERT_TRUE(strstr(broker.last, "\"problems\":[") - broker.last + 13 <= 900);
}

/* Each length of the last problem that fits, over the edge: the list's end
 * and the report's fit after it. */
static void test_problems_up_to_the_last_byte(void)
{
    static const char *const codes[5] = {
        "a2345678901234567890123456789012", "b2345678901234567890123456789012", "c2345678901234567890123456789012",
        "d2345678901234567890123456789012", "e2345678901234567890123456789012" };
    size_t longest = 0;

    for (size_t n = 2; n <= 32U; n++) {
        static char last_ones[2][33];
        iotc_stats_t before;
        size_t len;

        begin_after_first();
        run_s(600);
        before = client.stats;
        memset(&client.stats, 0xFF, sizeof(client.stats));
        client.stats.connected_s = UINT32_MAX - 1000U;
        memset(&client.peaks, 0xFF, sizeof(client.peaks));
        for (size_t i = 0; i < 5U; i++) {
            problem(codes[i], true);
        }
        for (size_t i = 0; i < 2U; i++) {
            size_t letters = i == 0U ? 2U : n;   /* n moves the end over the edge, byte by byte */

            memset(last_ones[i], 'x', letters);
            last_ones[i][0] = (char)('y' + i);
            last_ones[i][letters] = '\0';
            problem(last_ones[i], true);
        }
        for (size_t i = 0; i < IOTC_HEALTH_PROBLEMS; i++) {
            health.problems[i].count = UINT32_MAX;
        }
        (void)settle_with_broker();
        client.stats = before;
        client.stats.published++;
        len = strlen(broker.last);
        TEST_ASSERT_TRUE_MESSAGE(len > 900U && broker.last[len - 1U] == '}', broker.last);
        longest = len > longest ? len : longest;
        anew();
    }
    TEST_ASSERT_EQUAL_size_t(IOTC_HEALTH_PAYLOAD_MAX, longest);
    TEST_ASSERT_NULL(strstr(broker.last, "\"code\":\"zx"));   /* the longest had no room */
}

/* --- Starting (48.3) ------------------------------------------------------------------------ */

static void refuses_sections(const iotc_health_section_t *sections, size_t n)
{
    hcfg.sections = sections;
    hcfg.n_sections = n;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_health_init(&health, &client, &hcfg));
}

static void test_the_configuration_is_checked(void)
{
    static const char *const own[] = { "v",   "uptime_s", "interval_s", "client",   "platform",
                                       "app", "problems", "link",       "cellular", "wifi" };
    static const iotc_health_section_t twice[] = { { "a", write_nothing, NULL }, { "a", write_nothing, NULL } };
    iotc_health_section_t s = { "a", write_nothing, NULL };

    memset(&client, 0, sizeof(client));
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_health_init(&health, &client, &hcfg));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_health_init(NULL, &client, &hcfg));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_health_init(&health, NULL, &hcfg));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_health_init(&health, &client, NULL));
    hcfg.interval_s = 299;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_health_init(&health, &client, &hcfg));
    hcfg.interval_s = 86401;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_health_init(&health, &client, &hcfg));
    hcfg.interval_s = 86400;
    refuses_sections(NULL, 1);
    refuses_sections(twice, 2);
    refuses_sections(&s, IOTC_HEALTH_SECTIONS_MAX + 1U);
    for (size_t i = 0; i < sizeof(own) / sizeof(own[0]); i++) {
        s.name = own[i];
        refuses_sections(&s, 1);
    }
    s.name = "Boiler";
    refuses_sections(&s, 1);
    s.name = "boiler";
    s.write = NULL;
    refuses_sections(&s, 1);
    s.write = write_nothing;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_health_init(&health, &client, &hcfg));
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_health_init(&health, &client, &hcfg));   /* attached already */
}

/* An application that publishes without end (MQTT-12): the report says so,
 * and goes though nothing is left of the application's limit. It is over a
 * minute after the last refusal. */
static void test_an_application_over_its_limit_is_a_problem(void)
{
    cfg.limit.messages_per_s = 1;
    cfg.limit.reserve_s = 5;
    begin_after_first();
    run_s(600);
    for (unsigned int i = 0; i < 50U; i++) {
        (void)iotc_publish(&client, &msg, NULL);
        (void)settle_with_broker();
    }
    TEST_ASSERT_EQUAL_UINT(5, broker.data);
    run_s(1);
    TEST_ASSERT_EQUAL_UINT(1, broker.reports);
    assert_says("\"problems\":[{\"code\":\"publish_limit\",");
    assert_doesnt_say("ended_s");
    run_s(600);
    TEST_ASSERT_EQUAL_UINT(2, broker.reports);
    assert_says("\"code\":\"publish_limit\",");
    assert_says("ended_s");
}

/* With eight problems there already, it is told as soon as one has a place
 * to give. */
static void test_it_waits_for_a_place_among_the_problems(void)
{
    static const char *const codes[] = { "p1", "p2", "p3", "p4", "p5", "p6", "p7", "p8" };

    cfg.limit.messages_per_s = 1;
    cfg.limit.reserve_s = 1;
    begin_after_first();
    for (size_t i = 0; i < 8U; i++) {
        problem(codes[i], true);
    }
    for (unsigned int i = 0; i < 5U; i++) {
        (void)iotc_publish(&client, &msg, NULL);
        (void)settle_with_broker();
    }
    problem("p3", false);
    run_s(300);
    assert_says("\"code\":\"publish_limit\"");
    assert_doesnt_say("\"code\":\"p3\"");
}

/* The fixture's setUp() doesn't know the module's configuration. */
#define RUN(test) \
    do { \
        memset(&hcfg, 0, sizeof(hcfg)); \
        RUN_TEST(test); \
    } while (0)

int main(void)
{
    int result;

    reports_file = fopen(HEALTH_REPORTS, "w");
    if (reports_file == NULL) {
        return 1;
    }
    UNITY_BEGIN();
    RUN(test_each_report_takes_a_pings_place_on_a_quiet_day);
    RUN(test_with_short_intervals_the_reports_are_the_pings);
    RUN(test_without_pings_a_report_goes_at_its_time);
    RUN(test_a_due_report_follows_the_applications_message);
    RUN(test_a_due_report_waits_half_a_keep_alive_at_most);
    RUN(test_the_first_goes_within_a_random_minute);
    RUN(test_without_random_bytes_the_first_goes_at_once);
    RUN(test_a_reconnection_alone_sends_nothing);
    RUN(test_after_an_outage_the_due_report_waits_a_random_time);
    RUN(test_after_a_short_outage_too);
    RUN(test_a_month_offline_doesnt_hide_that_a_report_is_due);
    RUN(test_the_uptime_is_right_over_the_clocks_wrap);
    RUN(test_a_problem_is_told_at_once);
    RUN(test_a_problem_soon_after_a_report_waits_five_minutes);
    RUN(test_one_that_comes_and_goes_costs_little);
    RUN(test_a_change_while_the_report_is_on_its_way_is_told_too);
    RUN(test_a_change_just_before_the_report_is_written_is_told_as_now);
    RUN(test_problems_have_eight_places);
    RUN(test_of_two_ended_problems_the_first_gives_its_place);
    RUN(test_a_free_place_is_taken_before_an_ended_problems);
    RUN(test_a_server_that_ends_the_connection_at_each_report);
    RUN(test_and_one_that_keeps_the_session_too);
    RUN(test_what_didnt_arrive_is_in_the_next);
    RUN(test_the_connection_breaks_as_the_report_is_sent);
    RUN(test_without_room_the_applications_messages_go_first);
    RUN(test_the_applications_messages_leave_room_for_a_report);
#if !IOTC_MQTT_V311
    RUN(test_a_refused_report_is_tried_ever_more_rarely);
    RUN(test_a_server_without_qos_1_gets_none);
    RUN(test_a_server_with_small_packets_gets_none);
#endif
    RUN(test_a_device_tells_once_its_registration_is_answered);
    RUN(test_the_first_report_as_a_whole);
    RUN(test_the_work_is_added_up_and_only_said_when_given);
    RUN(test_ended_has_the_logs_reasons);
    RUN(test_a_part_that_fails_is_left_out_whole);
    RUN(test_a_part_that_doesnt_fit_is_left_out_whole);
    RUN(test_with_everything_at_its_longest_a_report_still_goes);
    RUN(test_problems_up_to_the_last_byte);
    RUN(test_an_application_over_its_limit_is_a_problem);
    RUN(test_it_waits_for_a_place_among_the_problems);
    RUN(test_the_configuration_is_checked);
    result = UNITY_END();
    return fclose(reports_file) == 0 ? result : 1;
}
