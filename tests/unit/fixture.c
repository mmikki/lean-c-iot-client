/* The connected client fixture shared by the core's tests: a fake PAL, a
 * client connected through the fake broker, the events it reports, the
 * messages it delivers, and helpers to read what it sent. */
#include "fixture.h"

#include <stdio.h>
#include <string.h>

uint32_t start_ms = 1000U;   /* the wrap tests move it */
iotc_publish_limit_t start_limit;
iotc_pal_t pal;
iotc_t client;
iotc_config_t cfg;
iotc_event_t events[MAX_EVENTS];
unsigned int n_events;
static uint32_t n_published;   /* IOTC_EV_PUBLISHED since connect_with() */
static bool publishes_counted;
size_t sent_pos;             /* how far the tests have read what the client sent */

fixture_rx_t rx[MAX_RX];
unsigned int n_rx;

/* Publishes again from the event callback, for the bounded step test. */
bool republish;

/* Called by connect_with() between iotc_init() and the first step. */
void (*after_init)(void);

const uint8_t payload[11] = "{\"t\":21.5}";
iotc_msg_t msg;

void on_message(void *ctx, const iotc_rx_msg_t *m)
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
        rx[n_rx].has_props = m->props != NULL;
        rx[n_rx].content_type[0] = '\0';
        if (m->props != NULL) {
            size_t c = m->props->content_type_len < sizeof(rx[0].content_type) - 1U ? m->props->content_type_len
                                                                                    : sizeof(rx[0].content_type) - 1U;
            if (m->props->content_type != NULL) {
                memcpy(rx[n_rx].content_type, m->props->content_type, c);
                rx[n_rx].content_type[c] = '\0';
            }
            rx[n_rx].payload_format = m->props->payload_format;
            rx[n_rx].expiry_s = m->props->expiry_s;
        }
        n_rx++;
    }
}

void on_event(void *ctx, const iotc_event_t *e)
{
    (void)ctx;
    if (n_events < MAX_EVENTS) {
        events[n_events++] = *e;
    }
    n_published += e->type == IOTC_EV_PUBLISHED ? 1U : 0U;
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
    cfg.limit = start_limit;
    n_events = 0;
    memset(&client, 0, sizeof(client));
    publishes_counted = false;
    n_rx = 0;
    republish = false;
    after_init = NULL;
    memset(&msg, 0, sizeof(msg));
    msg.topic = "d2c/SX100-000300/telemetry";
    msg.topic_len = (uint16_t)strlen(msg.topic);
    msg.payload = payload;
    msg.payload_len = sizeof(payload) - 1U;
}

/* LOG-5's sums, which hold whatever a test did: each attempt and each
 * connection ends once, for one reason, and each message has one result. */
static void assert_the_counters_add_up(void)
{
    iotc_stats_t s;
    uint32_t ended = 0;
    bool active = client.state != IOTC_IDLE && client.state != IOTC_BACKOFF;

    iotc_stats(&client, &s);
    for (unsigned int i = 0; i < IOTC_REASONS; i++) {
        ended += s.ended[i];
    }
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(s.connects, ended + (active ? 1U : 0U), "attempts and their ends");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, s.ended[IOTC_REASON_NONE], "an end without a reason");
    if (publishes_counted) {
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(n_published, s.published + s.not_published, "messages and their results");
    }
}

void tearDown(void)
{
    start_ms = 1000U;   /* if a wrap test failed half-way */
    assert_the_counters_add_up();
}

uint32_t step(void)
{
    uint32_t next = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_step(&client, pal.now_ms, &next));
    return next;
}

/* Steps until the client waits: until a step asks for a later time and
 * didn't wake the client (pal_wake), as the PALs' pal_wait() returns at
 * once after a wake. */
uint32_t settle(void)
{
    for (int i = 0; i < 50; i++) {
        unsigned int wakes = pal.wakes;
        uint32_t next = step();
        if (next != pal.now_ms && pal.wakes == wakes) {
            return next;
        }
    }
    TEST_FAIL_MESSAGE("the client never settles");
    return 0;
}

/* Connected, with the CONNECT read and the events cleared. */
void connect_with(void (*connack)(void))
{
    fake_packet_t k;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    n_published = 0;
    publishes_counted = cfg.on_event != NULL;
    if (after_init != NULL) {
        after_init();
    }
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

void plain_connack(void)
{
    fake_broker_connack(&pal, false, FAKE_RC_SUCCESS, 0);
}

void connected(void)
{
    connect_with(plain_connack);
}

static const uint8_t *limits;
static size_t n_limits;

static void limits_connack(void)
{
    fake_broker_connack_props(&pal, false, limits, n_limits);
}

void connected_with_limits(const uint8_t *props, size_t n)
{
    limits = props;
    n_limits = n;
    connect_with(limits_connack);
}

/* The next packet the client sent; fails the test if there is none. */
fake_packet_t sent(void)
{
    fake_packet_t k;
    memset(&k, 0, sizeof(k));
    TEST_ASSERT_TRUE_MESSAGE(fake_broker_next(&pal, &sent_pos, &k), "nothing more was sent");
    return k;
}

bool nothing_more_sent(void)
{
    return sent_pos == pal.tx_len;
}

fake_publish_t sent_publish(void)
{
    fake_packet_t k = sent();
    fake_publish_t p;
    TEST_ASSERT_TRUE(fake_broker_parse_publish(&k, &p));
    return p;
}

uint16_t sent_sub(uint8_t type, const char *filter)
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

const iotc_event_t *last_event(iotc_event_type_t type)
{
    for (unsigned int i = n_events; i > 0U; i--) {
        if (events[i - 1U].type == type) {
            return &events[i - 1U];
        }
    }
    TEST_FAIL_MESSAGE("no such event");
    return NULL;
}

unsigned int count_events(iotc_event_type_t type)
{
    unsigned int n = 0;
    for (unsigned int i = 0; i < n_events; i++) {
        n += events[i].type == type ? 1U : 0U;
    }
    return n;
}

iotc_sub_t sub_on(const char *filter, uint8_t qos)
{
    iotc_sub_t s;
    memset(&s, 0, sizeof(s));
    s.filter = filter;
    s.qos = qos;
    s.on_message = on_message;
    return s;
}

/* Subscribed, with SUBACK granting qos. */
void subscribed(iotc_sub_t *s)
{
    uint16_t packet_id;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, s));
    (void)settle();
    packet_id = sent_sub(0x80, s->filter);
    fake_broker_suback(&pal, packet_id, s->qos, NULL);
    (void)settle();
    TEST_ASSERT_TRUE(last_event(IOTC_EV_SUBSCRIBED)->u.subscription.ok);
}

/* The connection breaks: the server closes it. */
uint32_t refused_limit(unsigned int n)
{
    const iotc_backoff_t *b = &client.cfg.backoff;
    uint64_t limit = b->refused_ms;

    for (unsigned int i = 1U; i < n; i++) {
        limit = limit * 2U > b->refused_max_ms ? b->refused_max_ms : limit * 2U;
    }
    return (uint32_t)limit;
}

void assert_refused_delay(uint32_t delay, unsigned int n)
{
    uint32_t limit = refused_limit(n);
    char what[64];

    (void)snprintf(what, sizeof(what), "refusal %u: %u ms, limit %u ms", n, (unsigned int)delay, (unsigned int)limit);
    TEST_ASSERT_TRUE_MESSAGE(delay <= limit && delay >= limit - limit / 2U, what);
}

void lose(void)
{
    pal.rx_closed = true;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
}

/* After the backoff, connect again: CONNECT read, the broker not yet
 * answered. */
static void reconnecting(void)
{
    fake_packet_t k;

    pal.rx_closed = false;
    if ((int32_t)(client.deadline_ms - pal.now_ms) > 0) {
        pal.now_ms = client.deadline_ms;   /* forward only: a test may have moved the clock past it */
    }
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_MQTT_CONNECTING, iotc_state(&client));
    k = sent();
    TEST_ASSERT_EQUAL_HEX8(0x10, k.type);   /* CONNECT */
}

/* After the backoff, connect again: the broker answers with session_present,
 * and its Maximum Packet Size if max_packet isn't 0. */
void reconnect_max(bool session_present, uint32_t max_packet)
{
    reconnecting();
    fake_broker_connack(&pal, session_present, FAKE_RC_SUCCESS, max_packet);
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
}

void reconnect_with_limits(bool session_present, const uint8_t *props, size_t n)
{
    reconnecting();
    fake_broker_connack_props(&pal, session_present, props, n);
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
}

void reconnect(bool session_present)
{
    reconnect_max(session_present, 0);
}

void sub_failed_in_client(iotc_module_t *m, iotc_sub_t *s, iotc_fail_t why)
{
    iotc_event_t e;

    memset(&e, 0, sizeof(e));
    e.type = IOTC_EV_SUBSCRIBED;
    e.u.subscription.sub = s;
    e.u.subscription.ok = false;
    e.u.subscription.why = (uint8_t)why;
    m->on_event(m, &e);
}
