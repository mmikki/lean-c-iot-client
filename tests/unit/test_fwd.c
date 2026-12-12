/*
 * The forwarding module (src/fwd/fwd.c): the cloud through the fixture's
 * fake broker, the local broker through a fake transport whose bytes the
 * tests write and read (api-design.md, section 18.4, step 8e).
 */
#include <stdio.h>
#include <string.h>

#include "fixture.h"
#include "iotc/iotc_fwd.h"

#define WINDOW 3U
#define MAX_MESSAGE 512U
#define DOWN_BUFFER 1024U
#define CLOUD_UP "d2c/SX100-000300/fwd/"
#define CLOUD_DOWN "c2d/SX100-000300/fwd/"

static const char RULES[] =
    "{\"rules\":["
    "{\"name\":\"tele\",\"dir\":\"up\",\"from\":\"sensors/+\",\"to\":\"telemetry/{2}\"},"
    "{\"name\":\"cmd\",\"dir\":\"down\",\"from\":\"cmd/#\",\"to\":\"act/{#}\"}]}";

static iotc_fwd_t fwd;
static iotc_fwd_config_t fcfg;
#define MEM_SIZE 32768U
static uint64_t mem_words[MEM_SIZE / 8U];   /* aligned as iotc_fwd_init() needs */
#define mem ((uint8_t *)mem_words)
static iotc_fwd_transport_t tr;

/* --- The fake transport: the local broker's side ------------------------------ */

static uint8_t lin[4096];       /* the broker to the forwarder */
static size_t lin_len, lin_pos;
static bool lin_closed;
static uint8_t lout[8192];      /* the forwarder to the broker */
static size_t lout_len, lout_pos;
static int open_result;
static unsigned int opens, closes, watching;

static int t_open(void *ctx)
{
    (void)ctx;
    opens++;
    lin_len = lin_pos = 0;
    lin_closed = false;
    return open_result;
}

static int t_connected(void *ctx)
{
    (void)ctx;
    return 0;
}

static int t_send(void *ctx, const uint8_t *buf, size_t len)
{
    (void)ctx;
    TEST_ASSERT_TRUE(lout_len + len <= sizeof(lout));
    memcpy(&lout[lout_len], buf, len);
    lout_len += len;
    return (int)len;
}

static int t_recv(void *ctx, uint8_t *buf, size_t len)
{
    size_t n = lin_len - lin_pos;

    (void)ctx;
    if (n == 0U) {
        return lin_closed ? IOTC_PAL_CLOSED : IOTC_PAL_WOULD_BLOCK;
    }
    n = n < len ? n : len;
    memcpy(buf, &lin[lin_pos], n);
    lin_pos += n;
    return (int)n;
}

static void t_close(void *ctx)
{
    (void)ctx;
    closes++;
}

static void t_watch(void *ctx, unsigned int want)
{
    (void)ctx;
    watching = want;
}

static void broker_sends(const void *b, size_t n)
{
    TEST_ASSERT_TRUE(lin_len + n <= sizeof(lin));
    memcpy(&lin[lin_len], b, n);
    lin_len += n;
}

/* Step until the forwarder has read all the broker sent. */
static void pump(void)
{
    for (int i = 0; i < 50 && lin_pos < lin_len; i++) {
        (void)step();
    }
    TEST_ASSERT_EQUAL_size_t(lin_len, lin_pos);
    (void)settle();
}

/* A packet the forwarder sent the broker. */
typedef struct {
    uint8_t type;           /* the first byte */
    const uint8_t *body;
    size_t len;
} lpacket_t;

static bool local_next(lpacket_t *k)
{
    size_t rl = 0;
    unsigned int shift = 0;
    size_t i = lout_pos + 1U;

    if (lout_pos >= lout_len) {
        return false;
    }
    k->type = lout[lout_pos];
    do {
        rl |= (size_t)(lout[i] & 0x7FU) << shift;
        shift += 7U;
    } while ((lout[i++] & 0x80U) != 0U);
    k->body = &lout[i];
    k->len = rl;
    lout_pos = i + rl;
    return true;
}

static lpacket_t local_sent(uint8_t type_high)
{
    lpacket_t k;

    TEST_ASSERT_TRUE_MESSAGE(local_next(&k), "the forwarder sent the broker nothing more");
    TEST_ASSERT_EQUAL_HEX8(type_high, k.type & 0xF0U);
    return k;
}

static bool local_nothing_more(void)
{
    return lout_pos == lout_len;
}

static uint16_t u16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

/* A PUBLISH the forwarder sent: its topic, packet ID and payload. */
typedef struct {
    bool dup;
    uint8_t qos;
    bool retain;
    char topic[128];
    uint16_t id;
    char payload[64];
    /* MQTT 5's properties (FWD-13): -1 or false when it sent none. */
    int payload_format;
    int64_t expiry_s;
    bool has_ct;
    char content_type[160];
} lpublish_t;

static lpublish_t local_publish(void)
{
    lpacket_t k = local_sent(0x30);
    lpublish_t p;
    size_t tl = u16(k.body);
    size_t at = 2U + tl;

    memset(&p, 0, sizeof(p));
    p.dup = (k.type & 0x08U) != 0U;
    p.qos = (uint8_t)((k.type >> 1) & 3U);
    p.retain = (k.type & 1U) != 0U;
    memcpy(p.topic, &k.body[2], tl);
    if (p.qos != 0U) {
        p.id = u16(&k.body[at]);
        at += 2U;
    }
    p.payload_format = -1;
    p.expiry_s = -1;
    for (size_t i = at + 1U, end = at + 1U + k.body[at]; i < end;) {   /* properties, short */
        uint8_t id = k.body[i++];

        if (id == 0x01U) {
            p.payload_format = k.body[i++];
        } else if (id == 0x02U) {
            p.expiry_s = ((int64_t)u16(&k.body[i]) << 16) | u16(&k.body[i + 2U]);
            i += 4U;
        } else {
            size_t n = u16(&k.body[i]);

            TEST_ASSERT_EQUAL_HEX8(0x03, id);   /* the leg sends no others */
            TEST_ASSERT_TRUE(n < sizeof(p.content_type));
            memcpy(p.content_type, &k.body[i + 2U], n);
            p.has_ct = true;
            i += 2U + n;
        }
    }
    at += 1U + k.body[at];
    memcpy(p.payload, &k.body[at], k.len - at < sizeof(p.payload) - 1U ? k.len - at : sizeof(p.payload) - 1U);
    return p;
}

static uint16_t local_puback(void)
{
    lpacket_t k = local_sent(0x40);
    return u16(k.body);
}

/* Bytes of a string into a packet; a loop, as these aren't strings there. */
static size_t put(uint8_t *b, size_t i, const char *s, size_t n)
{
    for (size_t k = 0; k < n; k++) {
        b[i + k] = (uint8_t)s[k];
    }
    return i + n;
}

/* The broker's PUBLISH, with these properties' bytes (fewer than 128). */
static void broker_publish_props(uint8_t qos, uint16_t id, const char *topic, const char *body, bool dup,
                                 const uint8_t *props, size_t n_props)
{
    uint8_t b[512];
    size_t tl = strlen(topic);
    size_t pl = strlen(body);
    size_t rl = 2U + tl + (qos != 0U ? 2U : 0U) + 1U + n_props + pl;
    size_t i = 0;

    TEST_ASSERT_TRUE(rl < 16384U && rl + 3U <= sizeof(b));
    b[i++] = (uint8_t)(0x30U | (dup ? 0x08U : 0U) | (uint8_t)(qos << 1));
    if (rl > 127U) {
        b[i++] = (uint8_t)(0x80U | (rl & 0x7FU));   /* a variable byte integer */
        rl >>= 7;
    }
    b[i++] = (uint8_t)rl;
    b[i++] = (uint8_t)(tl >> 8);
    b[i++] = (uint8_t)tl;
    i = put(b, i, topic, tl);
    if (qos != 0U) {
        b[i++] = (uint8_t)(id >> 8);
        b[i++] = (uint8_t)id;
    }
    TEST_ASSERT_TRUE(n_props < 128U);
    b[i++] = (uint8_t)n_props;
    if (n_props != 0U) {
        memcpy(&b[i], props, n_props);
        i += n_props;
    }
    i = put(b, i, body, pl);
    broker_sends(b, i);
}

/* The broker's PUBLISH, with no properties. */
static void broker_publish(uint8_t qos, uint16_t id, const char *topic, const char *body, bool dup)
{
    broker_publish_props(qos, id, topic, body, dup, NULL, 0);
}

/* Property bytes: a payload format, a message expiry, a content type and a
 * user property, each left out when 0 or NULL; *n is their length. */
static const uint8_t *props_bytes(int payload_format, uint32_t expiry_s, const char *content_type, bool user_prop,
                                  size_t *n)
{
    static uint8_t b[128];
    size_t i = 0;

    if (payload_format >= 0) {
        b[i++] = 0x01;
        b[i++] = (uint8_t)payload_format;
    }
    if (expiry_s != 0U) {
        b[i++] = 0x02;
        b[i++] = (uint8_t)(expiry_s >> 24);
        b[i++] = (uint8_t)(expiry_s >> 16);
        b[i++] = (uint8_t)(expiry_s >> 8);
        b[i++] = (uint8_t)expiry_s;
    }
    if (content_type != NULL) {
        size_t cl = strlen(content_type);

        TEST_ASSERT_TRUE(i + 3U + cl <= sizeof(b));
        b[i++] = 0x03;
        b[i++] = (uint8_t)(cl >> 8);
        b[i++] = (uint8_t)cl;
        i = put(b, i, content_type, cl);
    }
    if (user_prop) {
        static const uint8_t up[] = { 0x26, 0, 1, 'k', 0, 1, 'v' };

        TEST_ASSERT_TRUE(i + sizeof(up) <= sizeof(b));
        memcpy(&b[i], up, sizeof(up));
        i += sizeof(up);
    }
    *n = i;
    return b;
}

static void broker_puback(uint16_t id)
{
    const uint8_t b[] = { 0x40, 0x02, (uint8_t)(id >> 8), (uint8_t)id };
    broker_sends(b, sizeof(b));
}

static const uint8_t CONNACK_NEW[] = { 0x20, 0x03, 0x00, 0x00, 0x00 };
static const uint8_t CONNACK_RESUMED[] = { 0x20, 0x03, 0x01, 0x00, 0x00 };

/* --- Setting up --------------------------------------------------------------- */

static void init_fwd(void)
{
    iotc_json_t j;

    TEST_ASSERT_TRUE(iotc_fwd_memory(&fcfg) <= MEM_SIZE);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_fwd_init(&fwd, &client, &fcfg, mem, MEM_SIZE));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_parse(&j, RULES, strlen(RULES)));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_fwd_set_rules(&fwd, &j, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_fwd_start(&fwd, &tr));
}

static iotc_fwd_stats_t stats(void)
{
    iotc_fwd_stats_t s;
    iotc_fwd_stats(&fwd, &s);
    return s;
}

/* The local broker answers CONNECT; with no session, SUBSCRIBE too. */
static void local_up(const uint8_t *connack, size_t n)
{
    lpacket_t k = local_sent(0x10);   /* CONNECT */

    (void)k;
    broker_sends(connack, n);
    pump();
    if (connack[2] == 0U) {
        uint8_t suback[] = { 0x90, 0x04, 0, 0, 0x00, 0x01 };
        lpacket_t s = local_sent(0x80);
        suback[2] = s.body[0];
        suback[3] = s.body[1];
        broker_sends(suback, sizeof(suback));
        pump();
    }
    TEST_ASSERT_EQUAL_INT(IOTC_FWD_LOCAL_READY, stats().local_state);
}

/* Both sides connected: the cloud subscribed to its down namespace, the
 * local broker with a new session. */
static void both_up(void)
{
    uint16_t id;

    after_init = init_fwd;
    connected();
    id = sent_sub(0x80, CLOUD_DOWN "#");
    fake_broker_suback(&pal, id, 1, NULL);
    (void)settle();
    local_up(CONNACK_NEW, sizeof(CONNACK_NEW));
}

/* The local broker closes the connection; after the backoff, the
 * forwarder connects again. */
static void local_reconnect(const uint8_t *connack, size_t n)
{
    lin_closed = true;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_FWD_LOCAL_IDLE, stats().local_state);
    pal.now_ms += 500U;
    (void)settle();
    local_up(connack, n);
}

void fwd_setup(void);
void fwd_setup(void)
{
    memset(&fwd, 0, sizeof(fwd));
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.broker = "127.0.0.1:1883";
    fcfg.window = WINDOW;
    fcfg.max_message = MAX_MESSAGE;
    fcfg.down_buffer = DOWN_BUFFER;
    fcfg.max_rules = 4;
    fcfg.stall_report_ms = 100;
    tr.open = t_open;
    tr.connected = t_connected;
    tr.send = t_send;
    tr.recv = t_recv;
    tr.close = t_close;
    tr.watch = t_watch;
    tr.ctx = NULL;
    lin_len = lin_pos = lout_len = lout_pos = 0;
    lin_closed = false;
    open_result = 0;
    opens = closes = watching = 0;
}

/* --- Configuration --------------------------------------------------------- */

static void test_configurations_that_cant_work_are_refused_with_why(void)
{
    static const struct {
        uint16_t window;
        uint32_t max_message;
        const char *local_down;
        const char *cloud_up;
        const char *why;
    } cases[] = {
        { 4, MAX_MESSAGE, NULL, NULL, "window" },           /* and the application's slot: 5 > 4 */
        { WINDOW, 1024, NULL, NULL, "message_size" },
        { WINDOW, MAX_MESSAGE, "cloud/out/in/", NULL, "namespace" },
        { WINDOW, MAX_MESSAGE, "cloud/+/", NULL, "namespace" },
        { WINDOW, MAX_MESSAGE, NULL, "d2c/other/", "namespace" },
        { WINDOW, MAX_MESSAGE, NULL, "d2c/{serial}/a/{serial}/", "namespace" },
    };

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int at;

        fcfg.window = cases[i].window;
        fcfg.max_message = cases[i].max_message;
        fcfg.ns.local_down = cases[i].local_down;
        fcfg.ns.cloud_up = cases[i].cloud_up;
        TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_fwd_init(&fwd, &client, &fcfg, mem, MEM_SIZE));
        at = fake_pal_find_log(&pal, "fwd.failed");
        TEST_ASSERT_TRUE(at >= 0);
        TEST_ASSERT_EQUAL_STRING(cases[i].why, fake_pal_log_str(&pal, at, "fwd_why"));
        fake_pal_init(&pal);
        pal.now_ms = start_ms;
    }
    fcfg.window = WINDOW;
    fcfg.max_message = MAX_MESSAGE;
    fcfg.ns.local_down = NULL;
    fcfg.ns.cloud_up = NULL;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_fwd_init(&fwd, &client, &fcfg, mem, iotc_fwd_memory(&fcfg) - 1U));
    TEST_ASSERT_EQUAL_STRING("memory", fake_pal_log_str(&pal, fake_pal_find_log(&pal, "fwd.failed"), "fwd_why"));
    TEST_ASSERT_EQUAL_UINT32(iotc_fwd_memory(&fcfg),
                             fake_pal_log_field(&pal, fake_pal_find_log(&pal, "fwd.failed"), "limit")->v.u32);
}

static void test_init_subscribes_to_the_down_namespace_and_says_so(void)
{
    uint8_t options = 0;
    uint16_t id = 0;
    char filter[128];
    fake_packet_t k;
    int at;

    after_init = init_fwd;
    connected();
    at = fake_pal_find_log(&pal, "fwd.started");
    TEST_ASSERT_TRUE(at >= 0);
    TEST_ASSERT_EQUAL_UINT32(WINDOW, fake_pal_log_field(&pal, at, "window")->v.u32);
    TEST_ASSERT_EQUAL_UINT32(MAX_MESSAGE, fake_pal_log_field(&pal, at, "limit")->v.u32);
    at = fake_pal_find_log(&pal, "fwd.rules");
    TEST_ASSERT_EQUAL_STRING("0", fake_pal_log_str(&pal, at, "rule_set"));
    TEST_ASSERT_EQUAL_STRING("applied", fake_pal_log_str(&pal, at, "cfg_result"));

    k = sent();
    TEST_ASSERT_TRUE(fake_broker_parse_sub(&k, &id, filter, sizeof(filter), &options));
    TEST_ASSERT_EQUAL_STRING(CLOUD_DOWN "#", filter);
    /* QoS 1, Retain As Published, Retain Handling 1 (FWD-12). */
    TEST_ASSERT_EQUAL_HEX8(0x01U | 0x08U | 0x10U, options);
    TEST_ASSERT_EQUAL_STRING("0", stats().version);
}

/* --- The local connection --------------------------------------------------- */

static void test_the_local_connection_subscribes_with_a_new_session(void)
{
    lpacket_t k;

    after_init = init_fwd;
    connected();
    TEST_ASSERT_EQUAL_UINT(1, opens);
    TEST_ASSERT_TRUE(local_next(&k));
    TEST_ASSERT_EQUAL_HEX8(0x10, k.type);
    lout_pos = 0;
    local_up(CONNACK_NEW, sizeof(CONNACK_NEW));
    TEST_ASSERT_EQUAL_UINT32(1, stats().local_connects);
    TEST_ASSERT_EQUAL_UINT32(0, stats().local_sessions_lost);
    TEST_ASSERT_TRUE((watching & IOTC_WAIT_READ) != 0U);
    TEST_ASSERT_TRUE(fake_pal_find_log(&pal, "fwd.local") >= 0);
}

static void test_a_lost_local_broker_is_tried_again_after_a_backoff(void)
{
    int at;

    both_up();
    lin_closed = true;
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(1, closes);
    at = fake_pal_find_log(&pal, "fwd.local");
    while (fake_pal_find_log_from(&pal, "fwd.local", at + 1) >= 0) {
        at = fake_pal_find_log_from(&pal, "fwd.local", at + 1);
    }
    TEST_ASSERT_EQUAL_STRING("closed", fake_pal_log_str(&pal, at, "local_why"));
    pal.now_ms += 499U;
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(1, opens);
    pal.now_ms += 1U;
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(2, opens);
}

/* --- Up ------------------------------------------------------------------------- */

static void test_qos1_up_is_acknowledged_locally_only_after_the_cloud(void)
{
    fake_publish_t p;

    both_up();
    broker_publish(1, 7, "cloud/out/sensors/t1", "21.5", false);
    pump();
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/t1", p.topic);
    TEST_ASSERT_EQUAL_UINT8(1, p.qos);
    TEST_ASSERT_TRUE(local_nothing_more());   /* no PUBACK yet */

    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT16(7, local_puback());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.forwarded);
    TEST_ASSERT_EQUAL_UINT32(1, stats().latency_hist[0]);
}

static void test_up_without_a_rule_is_dropped_and_acknowledged_at_once(void)
{
    iotc_fwd_rule_stats_t rs[4];

    both_up();
    broker_publish(1, 3, "cloud/out/other/t1", "x", false);
    pump();
    TEST_ASSERT_EQUAL_UINT16(3, local_puback());
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.dropped[IOTC_FWD_DROP_NO_RULE]);
    TEST_ASSERT_EQUAL_size_t(2, iotc_fwd_rule_stats(&fwd, rs, 4));
    TEST_ASSERT_EQUAL_STRING("tele", rs[0].name);
    TEST_ASSERT_EQUAL_UINT32(0, rs[0].counts.dropped[IOTC_FWD_DROP_NO_RULE]);
}

static void test_qos1_up_goes_again_after_the_cloud_reconnects(void)
{
    fake_publish_t p;

    both_up();
    broker_publish(1, 9, "cloud/out/sensors/t2", "1", false);
    pump();
    (void)sent_publish();
    lose();
    pal.now_ms += 300U;
    (void)settle();
    reconnect(false);
    (void)settle();
    /* The session is new: the down subscription is made again first. */
    fake_broker_suback(&pal, sent_sub(0x80, CLOUD_DOWN "#"), 1, NULL);
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/t2", p.topic);
    TEST_ASSERT_TRUE(local_nothing_more());
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT16(9, local_puback());
    /* The outage was a stall, reported as one (FWD-21). */
    TEST_ASSERT_EQUAL_UINT32(1, stats().stalls[IOTC_FWD_STALL_DISCONNECTED]);
    TEST_ASSERT_TRUE(fake_pal_find_log(&pal, "fwd.stall") >= 0);
}

static void test_qos0_up_is_dropped_while_the_window_is_full(void)
{
    fake_publish_t p[WINDOW];
    char topic[32];

    both_up();
    for (uint16_t i = 0; i < WINDOW; i++) {
        (void)snprintf(topic, sizeof(topic), "cloud/out/sensors/s%u", i);
        broker_publish(1, (uint16_t)(i + 1U), topic, "1", false);
    }
    pump();
    for (size_t i = 0; i < WINDOW; i++) {
        p[i] = sent_publish();
    }
    TEST_ASSERT_EQUAL_UINT16(WINDOW, stats().window_peak);
    broker_publish(0, 0, "cloud/out/sensors/q0", "1", false);
    pump();
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.dropped[IOTC_FWD_DROP_QOS0_STALL]);

    pal.now_ms += 150U;
    for (size_t i = 0; i < WINDOW; i++) {
        fake_broker_puback(&pal, p[i].packet_id, 0, NULL);
    }
    (void)settle();
    for (uint16_t i = 0; i < WINDOW; i++) {
        TEST_ASSERT_EQUAL_UINT16(i + 1U, local_puback());
    }
    TEST_ASSERT_EQUAL_UINT32(1, stats().stalls[IOTC_FWD_STALL_SLOTS_FULL]);
    TEST_ASSERT_TRUE(stats().window_full_ms >= 150U);

    /* QoS 0 waits a round trip more, then goes (FWD-16). */
    broker_publish(0, 0, "cloud/out/sensors/q0", "1", false);
    pump();
    TEST_ASSERT_EQUAL_UINT32(2, stats().up.dropped[IOTC_FWD_DROP_QOS0_STALL]);
    pal.now_ms += 150U;
    broker_publish(0, 0, "cloud/out/sensors/q0", "1", false);
    pump();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/q0", sent_publish().topic);
}

static void test_the_registration_gate_is_a_stall(void)
{
    static iotc_module_t holder;
    fake_publish_t p;

    both_up();
    holder.name = "holder";
    iotc_module_gate(&client, &holder, false);
    broker_publish(1, 4, "cloud/out/sensors/t1", "1", false);
    pump();
    TEST_ASSERT_TRUE(nothing_more_sent());
    pal.now_ms += 200U;
    (void)settle();
    iotc_module_gate(&client, &holder, true);
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/t1", p.topic);
    TEST_ASSERT_EQUAL_UINT32(1, stats().stalls[IOTC_FWD_STALL_GATED]);
}

static void test_the_publish_rate_is_a_stall(void)
{
    fake_publish_t p;

    /* One a second, two messages: the second waits a second in a rate stall,
     * with the window not full, so the stall ends as a rate stall (FWD-18). */
    fcfg.publish_per_s = 1;
    both_up();
    broker_publish(1, 1, "cloud/out/sensors/t1", "1", false);
    broker_publish(1, 2, "cloud/out/sensors/t1", "2", false);
    pump();
    (void)sent_publish();
    TEST_ASSERT_TRUE(nothing_more_sent());
    pal.now_ms += 1000U;
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/t1", p.topic);
    TEST_ASSERT_EQUAL_UINT32(1, stats().stalls[IOTC_FWD_STALL_RATE]);
}

static void test_the_rate_is_the_profiles_unless_set(void)
{
    cfg.profile = iotc_profile_aws_iot();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    init_fwd();
    TEST_ASSERT_EQUAL_UINT16(100, fwd.cfg.publish_per_s);
}

static void connack_small(void)
{
    fake_broker_connack(&pal, false, FAKE_RC_SUCCESS, 100);   /* the cloud's Maximum Packet Size */
}

static void test_messages_larger_than_a_side_takes_are_dropped(void)
{
    static char big[120];
    static char huge[MAX_MESSAGE + 1U];
    uint16_t id;

    /* Up: larger than the cloud's maximum packet, dropped, counted, and
     * acknowledged locally: it never can go (FWD-20). */
    memset(big, 'x', sizeof(big) - 1U);
    after_init = init_fwd;
    connect_with(connack_small);
    id = sent_sub(0x80, CLOUD_DOWN "#");
    fake_broker_suback(&pal, id, 1, NULL);
    (void)settle();
    local_up(CONNACK_NEW, sizeof(CONNACK_NEW));
    broker_publish(1, 6, "cloud/out/sensors/t1", big, false);
    pump();
    TEST_ASSERT_EQUAL_UINT16(6, local_puback());
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.dropped[IOTC_FWD_DROP_TOO_LARGE]);

    /* Down: larger than max_message, never cut short. */
    memset(huge, 'y', sizeof(huge) - 1U);
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/valve", huge, strlen(huge), 1, 31);
    (void)settle();
    TEST_ASSERT_TRUE(local_nothing_more());
    TEST_ASSERT_EQUAL_UINT32(1, stats().down.dropped[IOTC_FWD_DROP_TOO_LARGE]);
}

static void test_a_message_sent_again_after_a_kept_session_is_not_forwarded_twice(void)
{
    fake_publish_t p;

    both_up();
    broker_publish(1, 5, "cloud/out/sensors/t1", "1", false);
    pump();
    p = sent_publish();
    local_reconnect(CONNACK_RESUMED, sizeof(CONNACK_RESUMED));
    /* The cloud acknowledges while the local connection is down: the
     * PUBACK waits for the broker to send the message again. */
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_TRUE(local_nothing_more());
    broker_publish(1, 5, "cloud/out/sensors/t1", "1", true);
    pump();
    TEST_ASSERT_EQUAL_UINT16(5, local_puback());
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.forwarded);
}

static void test_a_lost_local_session_is_counted_and_its_messages_still_go(void)
{
    fake_publish_t p;

    both_up();
    broker_publish(1, 5, "cloud/out/sensors/t1", "1", false);
    pump();
    p = sent_publish();
    lin_closed = true;
    (void)settle();
    pal.now_ms += 500U;
    (void)settle();
    (void)local_sent(0x10);
    broker_sends(CONNACK_NEW, sizeof(CONNACK_NEW));
    pump();
    TEST_ASSERT_EQUAL_UINT32(1, stats().local_sessions_lost);
    TEST_ASSERT_TRUE(fake_pal_find_log(&pal, "fwd.session_lost") >= 0);
    /* The message is the forwarder's alone now: no PUBACK goes for it. */
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    (void)local_sent(0x80);   /* SUBSCRIBE */
    TEST_ASSERT_TRUE(local_nothing_more());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.forwarded);
}

/* --- Down ------------------------------------------------------------------------ */

static void test_down_goes_to_the_local_broker_and_counts_on_its_puback(void)
{
    lpublish_t lp;

    both_up();
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/valve", "on", 2, 1, 11);
    (void)settle();
    lp = local_publish();
    TEST_ASSERT_EQUAL_STRING("cloud/in/act/valve", lp.topic);
    TEST_ASSERT_EQUAL_STRING("on", lp.payload);
    TEST_ASSERT_EQUAL_UINT8(1, lp.qos);
    TEST_ASSERT_EQUAL_UINT32(0, stats().down.forwarded);
    broker_puback(lp.id);
    pump();
    TEST_ASSERT_EQUAL_UINT32(1, stats().down.forwarded);
}

static void test_down_without_a_rule_is_dropped(void)
{
    both_up();
    fake_broker_publish(&pal, CLOUD_DOWN "other/valve", "on", 2, 0, 0);
    (void)settle();
    TEST_ASSERT_TRUE(local_nothing_more());
    TEST_ASSERT_EQUAL_UINT32(1, stats().down.dropped[IOTC_FWD_DROP_NO_RULE]);
}

static void test_a_full_down_buffer_drops_qos0_first(void)
{
    static char big[300];

    memset(big, 'x', sizeof(big) - 1U);
    both_up();
    lin_closed = true;   /* the local broker is away: the buffer fills */
    (void)settle();
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/a", big, strlen(big), 0, 0);
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/b", big, strlen(big), 1, 21);
    (void)settle();
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/c", big, strlen(big), 1, 22);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(1, stats().down.dropped[IOTC_FWD_DROP_BUFFER_FULL]);
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/d", big, strlen(big), 1, 23);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(2, stats().down.dropped[IOTC_FWD_DROP_BUFFER_FULL]);
    TEST_ASSERT_TRUE(stats().down_buffer_peak <= DOWN_BUFFER);

    pal.now_ms += 500U;
    (void)settle();
    local_up(CONNACK_RESUMED, sizeof(CONNACK_RESUMED));
    TEST_ASSERT_EQUAL_STRING("cloud/in/act/c", local_publish().topic);
    TEST_ASSERT_EQUAL_STRING("cloud/in/act/d", local_publish().topic);
}

static void test_down_qos1_goes_again_after_a_local_reconnect_with_the_session(void)
{
    lpublish_t first;
    lpublish_t again;

    both_up();
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/valve", "on", 2, 1, 11);
    (void)settle();
    first = local_publish();
    local_reconnect(CONNACK_RESUMED, sizeof(CONNACK_RESUMED));
    again = local_publish();
    TEST_ASSERT_TRUE(again.dup);
    TEST_ASSERT_EQUAL_UINT16(first.id, again.id);
    broker_puback(again.id);
    pump();
    TEST_ASSERT_EQUAL_UINT32(1, stats().down.forwarded);
}

/* --- Properties (FWD-13) ------------------------------------------------------------ */

static void test_up_properties_go_to_the_cloud_and_others_are_dropped(void)
{
    fake_publish_t p;
    size_t n;
    const uint8_t *b = props_bytes(1, 60, "application/json", true, &n);

    both_up();
    broker_publish_props(1, 7, "cloud/out/sensors/t1", "{}", false, b, n);
    broker_publish(1, 8, "cloud/out/sensors/t2", "1", false);
    pump();
    p = sent_publish();
    TEST_ASSERT_EQUAL_INT(1, p.payload_format);
    TEST_ASSERT_EQUAL_INT64(60, p.expiry_s);
    TEST_ASSERT_TRUE(p.has_content_type);
    TEST_ASSERT_EQUAL_STRING("application/json", p.content_type);
    p = sent_publish();   /* none, as it had none */
    TEST_ASSERT_EQUAL_INT(-1, p.payload_format);
    TEST_ASSERT_EQUAL_INT64(-1, p.expiry_s);
    TEST_ASSERT_FALSE(p.has_content_type);
    TEST_ASSERT_EQUAL_UINT32(0, stats().up_props_dropped);
}

static void test_up_expiry_is_less_the_wait_and_a_message_run_out_is_dropped(void)
{
    static iotc_module_t holder;
    fake_publish_t p;
    size_t n;
    const uint8_t *b;

    both_up();
    holder.name = "holder";
    iotc_module_gate(&client, &holder, false);
    b = props_bytes(-1, 3, NULL, false, &n);
    broker_publish_props(1, 4, "cloud/out/sensors/t1", "1", false, b, n);
    b = props_bytes(-1, 1, NULL, false, &n);
    broker_publish_props(1, 5, "cloud/out/sensors/t2", "2", false, b, n);
    pump();
    TEST_ASSERT_TRUE(nothing_more_sent());
    pal.now_ms += 1500U;   /* in the window: 1.5 s */
    (void)settle();
    iotc_module_gate(&client, &holder, true);
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/t1", p.topic);
    TEST_ASSERT_EQUAL_INT64(2, p.expiry_s);   /* a second not yet over still counts */
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT16(5, local_puback());   /* t2 ran out: dropped for good */
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.dropped[IOTC_FWD_DROP_EXPIRED]);
    TEST_ASSERT_TRUE(fake_pal_find_log(&pal, "fwd.dropped") >= 0);
}

static void test_up_properties_the_cloud_cant_take_are_dropped_not_the_message(void)
{
    char long_type[IOTC_CONTENT_TYPE_MAX + 2];
    fake_publish_t p;
    size_t n;
    const uint8_t *b;

    memset(long_type, 'a', sizeof(long_type) - 1U);
    long_type[sizeof(long_type) - 1U] = '\0';
    both_up();
    b = props_bytes(1, 30, long_type, false, &n);
    broker_publish_props(1, 7, "cloud/out/sensors/t1", "x", false, b, n);
    pump();
    p = sent_publish();
    TEST_ASSERT_FALSE(p.has_content_type);
    TEST_ASSERT_EQUAL_INT(1, p.payload_format);
    TEST_ASSERT_EQUAL_INT64(30, p.expiry_s);
    b = props_bytes(-1, 0, "bad\xff", false, &n);   /* not UTF-8 */
    broker_publish_props(1, 8, "cloud/out/sensors/t1", "y", false, b, n);
    pump();
    p = sent_publish();
    TEST_ASSERT_EQUAL_MEMORY("y", p.payload, 1);
    TEST_ASSERT_FALSE(p.has_content_type);
    TEST_ASSERT_EQUAL_UINT32(2, stats().up_props_dropped);
    TEST_ASSERT_EQUAL_UINT32(0, stats().up.dropped[IOTC_FWD_DROP_BAD_TARGET]);
}

static void test_down_properties_go_to_the_local_broker_less_the_wait(void)
{
    lpublish_t lp;

    both_up();
    lin_closed = true;   /* the local broker is away */
    (void)settle();
    fake_broker_publish_props(&pal, CLOUD_DOWN "cmd/valve", "on", 2, 1, 11, "text/plain", 1, 5, true);
    fake_broker_publish_props(&pal, CLOUD_DOWN "cmd/valve", "off", 3, 1, 12, NULL, -1, 1, false);
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/valve", "plain", 5, 1, 13);
    (void)settle();
    pal.now_ms += 1500U;
    (void)settle();
    local_up(CONNACK_NEW, sizeof(CONNACK_NEW));
    lp = local_publish();
    TEST_ASSERT_EQUAL_STRING("on", lp.payload);
    TEST_ASSERT_EQUAL_INT(1, lp.payload_format);
    TEST_ASSERT_EQUAL_INT64(4, lp.expiry_s);
    TEST_ASSERT_TRUE(lp.has_ct);
    TEST_ASSERT_EQUAL_STRING("text/plain", lp.content_type);
    lp = local_publish();   /* "off" ran out in the buffer */
    TEST_ASSERT_EQUAL_STRING("plain", lp.payload);
    TEST_ASSERT_EQUAL_INT(-1, lp.payload_format);
    TEST_ASSERT_EQUAL_INT64(-1, lp.expiry_s);
    TEST_ASSERT_FALSE(lp.has_ct);
    TEST_ASSERT_EQUAL_UINT32(1, stats().down.dropped[IOTC_FWD_DROP_EXPIRED]);
}

static void test_down_properties_the_broker_cant_take_are_dropped_not_the_message(void)
{
    lpublish_t lp;

    both_up();
    fake_broker_publish_props(&pal, CLOUD_DOWN "cmd/valve", "on", 2, 0, 0, "bad\xff", 1, 0, false);
    (void)settle();
    lp = local_publish();
    TEST_ASSERT_EQUAL_STRING("on", lp.payload);
    TEST_ASSERT_FALSE(lp.has_ct);
    TEST_ASSERT_EQUAL_INT(1, lp.payload_format);
    TEST_ASSERT_EQUAL_UINT32(1, stats().down_props_dropped);
}

/* --- The rules from the cloud ---------------------------------------------------------- */

static void test_the_domain_checks_then_applies_and_keeps_counts_by_name(void)
{
    static const char next[] =
        "{\"rules\":[{\"name\":\"tele\",\"dir\":\"up\",\"from\":\"sensors/#\",\"to\":\"t/{#}\"}]}";
    static const char overlapping[] =
        "{\"rules\":[{\"name\":\"a\",\"dir\":\"up\",\"from\":\"x/#\",\"to\":\"a\"},"
        "{\"name\":\"b\",\"dir\":\"up\",\"from\":\"x/+\",\"to\":\"b\"}]}";
    const iotc_cfg_domain_t *d;
    iotc_fwd_rule_stats_t rs[2];
    iotc_cfg_when_t when;
    const char *reason = NULL;
    iotc_json_t j;
    fake_publish_t p;

    both_up();
    broker_publish(0, 0, "cloud/out/sensors/t1", "1", false);
    pump();
    (void)sent_publish();
    d = iotc_fwd_domain(&fwd);
    TEST_ASSERT_EQUAL_STRING("fwd", d->name);

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_parse(&j, overlapping, strlen(overlapping)));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, d->check(d->ctx, &j, &when, &reason));
    TEST_ASSERT_NOT_NULL(reason);
    TEST_ASSERT_EQUAL_STRING("overlap",
                             fake_pal_log_str(&pal, fake_pal_find_log_from(&pal, "fwd.rules", fake_pal_find_log(&pal, "fwd.rules") + 1), "fwd_why"));

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_parse(&j, next, strlen(next)));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, d->check(d->ctx, &j, &when, &reason));
    TEST_ASSERT_EQUAL_INT(IOTC_CFG_NOW, when);
    d->apply(d->ctx, &j, "12");
    TEST_ASSERT_EQUAL_STRING("12", stats().version);
    TEST_ASSERT_EQUAL_size_t(1, iotc_fwd_rule_stats(&fwd, rs, 2));
    TEST_ASSERT_EQUAL_UINT32(1, rs[0].counts.forwarded);   /* "tele" kept its count */

    broker_publish(0, 0, "cloud/out/sensors/a/b", "1", false);
    pump();
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "t/a/b", p.topic);
}

static void test_a_cloud_receive_maximum_below_the_window_is_logged(void)
{
    int at;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    init_fwd();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    pal.resolve_result = 0;
    pal.connect_result = 0;
    (void)settle();
    fake_broker_connack_receive_max(&pal, 2);
    (void)settle();
    at = fake_pal_find_log(&pal, "fwd.window");
    TEST_ASSERT_TRUE(at >= 0);
    TEST_ASSERT_EQUAL_UINT32(WINDOW, fake_pal_log_field(&pal, at, "window")->v.u32);
    TEST_ASSERT_EQUAL_UINT32(2, fake_pal_log_field(&pal, at, "limit")->v.u32);
}

int main(void)
{
    UNITY_BEGIN();
#define RUN(t) do { fwd_setup(); RUN_TEST(t); } while (0)
    RUN(test_configurations_that_cant_work_are_refused_with_why);
    RUN(test_init_subscribes_to_the_down_namespace_and_says_so);
    RUN(test_the_local_connection_subscribes_with_a_new_session);
    RUN(test_a_lost_local_broker_is_tried_again_after_a_backoff);
    RUN(test_qos1_up_is_acknowledged_locally_only_after_the_cloud);
    RUN(test_up_without_a_rule_is_dropped_and_acknowledged_at_once);
    RUN(test_qos1_up_goes_again_after_the_cloud_reconnects);
    RUN(test_qos0_up_is_dropped_while_the_window_is_full);
    RUN(test_the_registration_gate_is_a_stall);
    RUN(test_the_publish_rate_is_a_stall);
    RUN(test_the_rate_is_the_profiles_unless_set);
    RUN(test_messages_larger_than_a_side_takes_are_dropped);
    RUN(test_a_message_sent_again_after_a_kept_session_is_not_forwarded_twice);
    RUN(test_a_lost_local_session_is_counted_and_its_messages_still_go);
    RUN(test_down_goes_to_the_local_broker_and_counts_on_its_puback);
    RUN(test_down_without_a_rule_is_dropped);
    RUN(test_a_full_down_buffer_drops_qos0_first);
    RUN(test_down_qos1_goes_again_after_a_local_reconnect_with_the_session);
    RUN(test_up_properties_go_to_the_cloud_and_others_are_dropped);
    RUN(test_up_expiry_is_less_the_wait_and_a_message_run_out_is_dropped);
    RUN(test_up_properties_the_cloud_cant_take_are_dropped_not_the_message);
    RUN(test_down_properties_go_to_the_local_broker_less_the_wait);
    RUN(test_down_properties_the_broker_cant_take_are_dropped_not_the_message);
    RUN(test_the_domain_checks_then_applies_and_keeps_counts_by_name);
    RUN(test_a_cloud_receive_maximum_below_the_window_is_logged);
#undef RUN
    return UNITY_END();
}
