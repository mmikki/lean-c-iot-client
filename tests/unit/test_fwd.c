/*
 * The forwarding module (src/fwd/fwd.c): the cloud through the fixture's
 * fake broker, the local broker through a fake transport whose bytes the
 * tests write and read (api-design.md, section 18.4, step 8e).
 */
#include <psa/crypto.h>
#include <stdio.h>
#include <string.h>

#include "fixture.h"
#include "iotc/iotc_fwd.h"
#include "local_leg.h"
#include "recon_cbor.h"
#include "recon_psa.h"
#include "rules.h"

#define WINDOW 3U
#define MAX_MESSAGE 512U
#define DOWN_BUFFER 1024U
#define CLOUD_UP "d2c/SX100-000300/fwd/"
#define CLOUD_DOWN "c2d/SX100-000300/fwd/"

static const char RULES[] =
    "{\"rules\":["
    "{\"name\":\"tele\",\"dir\":\"up\",\"from\":\"sensors/+\",\"to\":\"telemetry/{2}\"},"
    "{\"name\":\"cmd\",\"dir\":\"down\",\"from\":\"cmd/#\",\"to\":\"act/{#}\"},"
    "{\"name\":\"stat\",\"dir\":\"up\",\"from\":\"stats/#\",\"to\":\"stats/{#}\",\"retain\":true},"
    "{\"name\":\"cfg\",\"dir\":\"down\",\"from\":\"cfg/#\",\"to\":\"cfg/{#}\",\"retain\":true}]}";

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
static int connected_result;    /* what connected() says after an open of IOTC_PAL_PENDING */
static bool send_blocked;       /* the socket takes nothing: IOTC_PAL_WOULD_BLOCK */
static int send_error;          /* not 0: send() fails with it */
static int recv_error;          /* not 0: recv() fails with it */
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
    return connected_result;
}

static int t_send(void *ctx, const uint8_t *buf, size_t len)
{
    (void)ctx;
    if (send_error != 0) {
        return send_error;
    }
    if (send_blocked) {
        return IOTC_PAL_WOULD_BLOCK;
    }
    TEST_ASSERT_TRUE(lout_len + len <= sizeof(lout));
    memcpy(&lout[lout_len], buf, len);
    lout_len += len;
    return (int)len;
}

static int t_recv(void *ctx, uint8_t *buf, size_t len)
{
    size_t n = lin_len - lin_pos;

    (void)ctx;
    if (recv_error != 0) {
        return recv_error;
    }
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

/* The broker's PUBLISH, with these flags (0x08 DUP, 0x01 RETAIN) and
 * properties' bytes (fewer than 128). */
static void broker_publish_props(uint8_t qos, uint16_t id, const char *topic, const char *body, uint8_t flags,
                                 const uint8_t *props, size_t n_props)
{
    uint8_t b[1024];
    size_t tl = strlen(topic);
    size_t pl = strlen(body);
    size_t rl = 2U + tl + (qos != 0U ? 2U : 0U) + 1U + n_props + pl;
    size_t i = 0;

    TEST_ASSERT_TRUE(rl < 16384U && rl + 3U <= sizeof(b));
    b[i++] = (uint8_t)(0x30U | flags | (uint8_t)(qos << 1));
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
    broker_publish_props(qos, id, topic, body, dup ? 0x08U : 0U, NULL, 0);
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

/* A PUBACK with a reason code, such as a refusal (0x80 or more). */
static void broker_puback_reason(uint16_t id, uint8_t reason)
{
    const uint8_t b[] = { 0x40, 0x03, (uint8_t)(id >> 8), (uint8_t)id, reason };
    broker_sends(b, sizeof(b));
}

/* The local connection's last end, as fwd.local logged it: "none" if none. */
static const char *last_local_why(void)
{
    const char *why = "none";

    for (int i = fake_pal_find_log(&pal, "fwd.local"); i >= 0; i = fake_pal_find_log_from(&pal, "fwd.local", i + 1)) {
        const char *w = fake_pal_log_str(&pal, i, "local_why");
        if (w[0] != '\0' && strcmp(w, "none") != 0) {
            why = w;
        }
    }
    return why;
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

/* The cloud connected and subscribed to its down namespace; the local
 * connection open, its CONNECT not yet answered. */
static void cloud_up(void)
{
    uint16_t id;

    after_init = init_fwd;
    connected();
    id = sent_sub(0x80, CLOUD_DOWN "#");
    fake_broker_suback(&pal, id, 1, NULL);
    (void)settle();
}

/* Both sides connected, the local broker with this CONNACK. */
static void both_up_with(const uint8_t *connack, size_t n)
{
    cloud_up();
    local_up(connack, n);
}

/* Both sides connected: the local broker with a new session. */
static void both_up(void)
{
    both_up_with(CONNACK_NEW, sizeof(CONNACK_NEW));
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
    connected_result = 0;
    send_blocked = false;
    send_error = 0;
    recv_error = 0;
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
        { WINDOW, MAX_MESSAGE, "x", NULL, "namespace" },               /* too short */
        { WINDOW, MAX_MESSAGE, "cloud/in", NULL, "namespace" },        /* no '/' at the end */
        { WINDOW, MAX_MESSAGE, "/cloud/in/", NULL, "namespace" },      /* an empty first level */
        { WINDOW, MAX_MESSAGE, "cloud//in/", NULL, "namespace" },      /* an empty level */
        { WINDOW, MAX_MESSAGE, NULL, "d2c/{serial}/a}/", "namespace" },
        { WINDOW, MAX_MESSAGE, NULL,
          "d2c/{serial}/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/",
          "namespace" },                                                /* longer than a topic may be */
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

/* No default is right for a device that forwards for others: a forwarder on
 * a client with one doesn't start (FWD-36). None at all is a choice too. */
static void test_a_forwarder_wants_the_devices_limit_set(void)
{
    static const struct {
        uint32_t messages, bytes;
        bool ok;
    } cases[] = {
        { 0, 0, false }, { 100, 0, false }, { 0, 100000, false }, { 100, 100000, true }, { IOTC_NO_LIMIT, IOTC_NO_LIMIT, true },
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        tearDown();
        setUp();
        cfg.limit.messages_per_s = cases[i].messages;
        cfg.limit.bytes_per_s = cases[i].bytes;
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
        TEST_ASSERT_EQUAL_INT(cases[i].ok ? IOTC_OK : IOTC_E_ARG, iotc_fwd_init(&fwd, &client, &fcfg, mem, MEM_SIZE));
        if (!cases[i].ok) {
            TEST_ASSERT_EQUAL_STRING("publish_limit",
                                     fake_pal_log_str(&pal, fake_pal_find_log(&pal, "fwd.failed"), "fwd_why"));
        }
    }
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
    TEST_ASSERT_EQUAL_size_t(4, iotc_fwd_rule_stats(&fwd, rs, 4));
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

/* The millisecond clock is 32 bits: half of it is 24.9 days. main() starts
 * the forwarder at several times, as on a device that has run that long. */
static void test_qos0_up_goes_whatever_the_clock_says_at_the_start(void)
{
    both_up();
    broker_publish(0, 0, "cloud/out/sensors/q0", "1", false);
    pump();
    TEST_ASSERT_EQUAL_UINT32(0, stats().up.dropped[IOTC_FWD_DROP_QOS0_STALL]);
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/q0", sent_publish().topic);
}

static void test_a_window_full_a_month_ago_holds_no_qos0(void)
{
    fake_publish_t p[WINDOW];

    both_up();
    for (uint16_t i = 0; i < WINDOW; i++) {
        char topic[32];

        (void)snprintf(topic, sizeof(topic), "cloud/out/sensors/s%u", i);
        broker_publish(1, (uint16_t)(i + 1U), topic, "1", false);
    }
    pump();
    for (size_t i = 0; i < WINDOW; i++) {
        p[i] = sent_publish();
    }
    pal.now_ms += 150U;
    for (size_t i = 0; i < WINDOW; i++) {
        fake_broker_puback(&pal, p[i].packet_id, 0, NULL);
    }
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(1, stats().stalls[IOTC_FWD_STALL_SLOTS_FULL]);
    for (int day = 0; day < 30; day++) {
        pal.now_ms += 86400000U;
        static const uint8_t pingresp[] = { 0xD0, 0 };

        (void)settle();                       /* a ping on both connections, */
        broker_sends(pingresp, sizeof(pingresp));
        fake_broker_pingresp(&pal);           /* and its answers */
        pump();
    }
    for (uint16_t i = 0; i < WINDOW; i++) {
        TEST_ASSERT_EQUAL_UINT16(i + 1U, local_puback());
    }
    broker_publish(0, 0, "cloud/out/sensors/q0", "1", false);
    pump();
    TEST_ASSERT_EQUAL_UINT32(0, stats().up.dropped[IOTC_FWD_DROP_QOS0_STALL]);
    TEST_ASSERT_EQUAL_UINT32(WINDOW + 1U, stats().up.forwarded);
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

/* The client's own limit (MQTT-12) counts the forwarder's messages too: a
 * QoS 1 message waits for it, in a rate stall, and isn't lost. */
static void test_the_clients_limit_is_a_rate_stall_too(void)
{
    uint32_t next;

    cfg.limit.messages_per_s = 1;
    cfg.limit.reserve_s = 1;
    both_up();
    broker_publish(1, 1, "cloud/out/sensors/t1", "1", false);
    broker_publish(1, 2, "cloud/out/sensors/t1", "2", false);
    pump();
    (void)sent_publish();
    TEST_ASSERT_TRUE(nothing_more_sent());
    next = settle();        /* it sleeps until there is room, and no longer */
    TEST_ASSERT_TRUE(next - pal.now_ms >= 1U && next - pal.now_ms <= 1000U);
    pal.now_ms += 1000U;
    (void)settle();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/t1", sent_publish().topic);
    TEST_ASSERT_EQUAL_UINT32(1, stats().stalls[IOTC_FWD_STALL_RATE]);
    TEST_ASSERT_EQUAL_UINT32(0, stats().stalls[IOTC_FWD_STALL_SLOTS_FULL]);
}

static void test_qos0_up_over_the_clients_limit_is_dropped_and_counted(void)
{
    cfg.limit.messages_per_s = 1;
    cfg.limit.reserve_s = 1;
    both_up();
    broker_publish(0, 0, "cloud/out/sensors/t1", "1", false);
    broker_publish(0, 0, "cloud/out/sensors/t1", "2", false);
    pump();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/t1", sent_publish().topic);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.dropped[IOTC_FWD_DROP_QOS0_STALL]);
}

static void test_the_rate_is_the_profiles_unless_set(void)
{
    cfg.profile = iotc_profile_aws_iot();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    init_fwd();
    TEST_ASSERT_EQUAL_UINT16(100, fwd.cfg.publish_per_s);
}

static void test_messages_larger_than_a_side_takes_are_dropped(void)
{
    /* The product's cloud takes payloads of 100 bytes at most. */
    static const iotc_profile_t small = { 256, 7, 128, 0, UINT16_MAX, 100, NULL, 0 };
    static char big[120];
    static char huge[MAX_MESSAGE + 1U];
    uint16_t id;
    int i;

    /* Up: larger than the profile's limit, dropped, counted, and
     * acknowledged locally: no connection takes it (FWD-20). Said once a
     * connection, at error level: a sender that doesn't know the product's
     * limit (cloud-interop.md, question 2). */
    memset(big, 'x', sizeof(big) - 1U);
    cfg.profile = &small;
    after_init = init_fwd;
    connect_with(plain_connack);
    id = sent_sub(0x80, CLOUD_DOWN "#");
    fake_broker_suback(&pal, id, 1, NULL);
    (void)settle();
    local_up(CONNACK_NEW, sizeof(CONNACK_NEW));
    broker_publish(1, 6, "cloud/out/sensors/t1", big, false);
    broker_publish(1, 7, "cloud/out/sensors/t1", big, false);
    pump();
    TEST_ASSERT_EQUAL_UINT16(6, local_puback());
    TEST_ASSERT_EQUAL_UINT16(7, local_puback());
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT32(2, stats().up.dropped[IOTC_FWD_DROP_TOO_LARGE]);
    TEST_ASSERT_EQUAL_UINT32(0, stats().over_server);
    i = fake_pal_find_log(&pal, "fwd.too_large");
    TEST_ASSERT_TRUE(i >= 0);
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_ERROR, pal.log[i < 0 ? 0 : i].e.level);
    TEST_ASSERT_EQUAL_STRING("tele", fake_pal_log_str(&pal, i, "rule"));
    TEST_ASSERT_EQUAL_UINT32(sizeof(big) - 1U, fake_pal_log_field(&pal, i, "bytes")->v.u32);
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log_from(&pal, "fwd.too_large", i + 1));   /* once */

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
    broker_publish_props(1, 7, "cloud/out/sensors/t1", "{}", 0, b, n);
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
    broker_publish_props(1, 4, "cloud/out/sensors/t1", "1", 0, b, n);
    b = props_bytes(-1, 1, NULL, false, &n);
    broker_publish_props(1, 5, "cloud/out/sensors/t2", "2", 0, b, n);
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
    broker_publish_props(1, 7, "cloud/out/sensors/t1", "x", 0, b, n);
    pump();
    p = sent_publish();
    TEST_ASSERT_FALSE(p.has_content_type);
    TEST_ASSERT_EQUAL_INT(1, p.payload_format);
    TEST_ASSERT_EQUAL_INT64(30, p.expiry_s);
    b = props_bytes(-1, 0, "bad\xff", false, &n);   /* not UTF-8 */
    broker_publish_props(1, 8, "cloud/out/sensors/t1", "y", 0, b, n);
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

/* --- The cloud's and the local broker's answers, and their limits -------------------- */

static void test_a_refused_up_publish_is_dropped_and_acknowledged_locally(void)
{
    fake_publish_t p;

    both_up();
    broker_publish(1, 7, "cloud/out/sensors/t1", "1", false);
    pump();
    p = sent_publish();
    fake_broker_puback(&pal, p.packet_id, 0x87, NULL);   /* not authorized */
    (void)settle();
    TEST_ASSERT_EQUAL_UINT16(7, local_puback());   /* dropped for good: the broker needn't keep it */
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.dropped[IOTC_FWD_DROP_REFUSED]);
    TEST_ASSERT_EQUAL_UINT32(0, stats().up.forwarded);
}

static void test_an_up_publish_that_runs_out_in_the_clients_session_is_dropped(void)
{
    size_t n;
    const uint8_t *b = props_bytes(-1, 1, NULL, false, &n);

    cfg.clean_session = false;   /* the session keeps the publish to send again */
    both_up();
    broker_publish_props(1, 7, "cloud/out/sensors/t1", "1", 0, b, n);
    pump();
    (void)sent_publish();
    pal.now_ms += 1500U;   /* no PUBACK: the client would send it again */
    lose();
    reconnect(true);
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());   /* ran out: IOTC_PUB_EXPIRED, not sent again */
    TEST_ASSERT_EQUAL_UINT16(7, local_puback());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.dropped[IOTC_FWD_DROP_EXPIRED]);
}

static void test_qos0_up_over_the_publish_rate_is_dropped(void)
{
    fcfg.publish_per_s = 1;
    both_up();
    broker_publish(0, 0, "cloud/out/sensors/t1", "1", false);
    broker_publish(0, 0, "cloud/out/sensors/t1", "2", false);
    pump();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/t1", sent_publish().topic);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.dropped[IOTC_FWD_DROP_QOS0_STALL]);
}

static void test_more_than_the_window_from_the_broker_ends_the_local_connection(void)
{
    fake_publish_t p[WINDOW];

    both_up();
    for (uint16_t i = 0; i < WINDOW; i++) {
        broker_publish(1, (uint16_t)(i + 1U), "cloud/out/sensors/t1", "1", false);
    }
    pump();
    for (size_t i = 0; i < WINDOW; i++) {
        p[i] = sent_publish();
    }
    local_reconnect(CONNACK_RESUMED, sizeof(CONNACK_RESUMED));
    /* The window is full of messages from the last connection; the broker
     * sends a new one before sending those again. */
    broker_publish(1, 20, "cloud/out/sensors/t1", "new", false);
    pump();
    TEST_ASSERT_EQUAL_STRING("overrun", last_local_why());
    TEST_ASSERT_EQUAL_INT(IOTC_FWD_LOCAL_IDLE, stats().local_state);
    TEST_ASSERT_TRUE(nothing_more_sent());

    /* Nothing is lost: the cloud has them, and the broker sends them again. */
    for (size_t i = 0; i < WINDOW; i++) {
        fake_broker_puback(&pal, p[i].packet_id, 0, NULL);
    }
    (void)settle();
    pal.now_ms += 1000U;   /* the backoff, doubled */
    (void)settle();
    local_up(CONNACK_RESUMED, sizeof(CONNACK_RESUMED));
    for (uint16_t i = 0; i < WINDOW; i++) {
        broker_publish(1, (uint16_t)(i + 1U), "cloud/out/sensors/t1", "1", true);
    }
    pump();
    for (uint16_t i = 0; i < WINDOW; i++) {
        TEST_ASSERT_EQUAL_UINT16(i + 1U, local_puback());
    }
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT32(WINDOW, stats().up.forwarded);
}

/* Fill the local connection's send buffer exactly, with QoS 0 down
 * messages, while the socket takes nothing. */
static void fill_local_send_buffer(void)
{
    static char body[MAX_MESSAGE];
    size_t room = MAX_MESSAGE + IOTC_LEG_PUBLISH_OVERHEAD + IOTC_LEG_PROPS_MAX + IOTC_LEG_TX_SPARE;

    memset(body, 'x', sizeof(body));
    send_blocked = true;
    while (room > 0U) {
        /* A PUBLISH to "cloud/in/act/v" is its payload and 20 bytes, for
         * payloads of 111 bytes or more. */
        size_t packet = room >= 1020U ? 510U : room > 518U ? room / 2U : room;

        TEST_ASSERT_TRUE(packet >= 131U);
        fake_broker_publish(&pal, CLOUD_DOWN "cmd/v", body, packet - 20U, 0, 0);
        (void)settle();
        room -= packet;
    }
}

static void test_local_pubacks_wait_for_room_in_the_send_buffer(void)
{
    fake_publish_t p;
    int down = 0;
    lpacket_t k;

    both_up();
    broker_publish(1, 7, "cloud/out/sensors/t1", "1", false);
    pump();
    p = sent_publish();
    fill_local_send_buffer();
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/v", "later", 5, 0, 0);   /* waits in the down buffer */
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_TRUE(local_nothing_more());

    send_blocked = false;
    pal.now_ms += 10U;
    (void)settle();
    while (local_next(&k) && (k.type & 0xF0U) == 0x30U) {
        down++;
    }
    TEST_ASSERT_EQUAL_HEX8(0x40, k.type & 0xF0U);   /* the PUBACK, once there was room */
    TEST_ASSERT_EQUAL_UINT16(7, u16(k.body));
    while (local_next(&k)) {
        TEST_ASSERT_EQUAL_HEX8(0x30, k.type & 0xF0U);
        down++;
    }
    TEST_ASSERT_EQUAL_INT(4, down);   /* the three that filled it, and the one that waited */
    TEST_ASSERT_EQUAL_UINT32(4, stats().down.forwarded);
}

static const uint8_t CONNACK_RECEIVE_MAX_1[] = { 0x20, 0x06, 0x00, 0x00, 0x03, 0x21, 0x00, 0x01 };

static void test_down_waits_for_the_brokers_receive_maximum(void)
{
    lpublish_t first;
    lpublish_t second;

    both_up_with(CONNACK_RECEIVE_MAX_1, sizeof(CONNACK_RECEIVE_MAX_1));
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/valve", "1", 1, 1, 11);
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/valve", "2", 1, 1, 12);
    (void)settle();
    first = local_publish();
    TEST_ASSERT_EQUAL_STRING("1", first.payload);
    TEST_ASSERT_TRUE(local_nothing_more());   /* one in flight at most */
    broker_puback(first.id);
    pump();
    second = local_publish();
    TEST_ASSERT_EQUAL_STRING("2", second.payload);
    broker_puback(second.id);
    pump();
    TEST_ASSERT_EQUAL_UINT32(2, stats().down.forwarded);
}

/* A broker that takes packets of 64 bytes at most, and no retained messages. */
static const uint8_t CONNACK_SMALL_NO_RETAIN[] = { 0x20, 0x0A, 0x00, 0x00, 0x07, 0x27, 0x00, 0x00, 0x00, 0x40, 0x25, 0x00 };

static void test_down_messages_the_broker_cant_take_are_dropped(void)
{
    static char big[100];
    lpublish_t lp;

    memset(big, 'b', sizeof(big));
    both_up_with(CONNACK_SMALL_NO_RETAIN, sizeof(CONNACK_SMALL_NO_RETAIN));
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/valve", big, sizeof(big), 1, 11);
    fake_broker_publish_retained(&pal, CLOUD_DOWN "cfg/mode", "eco", 3, 1, 12);
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/valve", "on", 2, 1, 13);
    (void)settle();
    lp = local_publish();
    TEST_ASSERT_EQUAL_STRING("on", lp.payload);   /* the others dropped, this one not held up */
    TEST_ASSERT_TRUE(local_nothing_more());
    TEST_ASSERT_EQUAL_UINT32(1, stats().down.dropped[IOTC_FWD_DROP_TOO_LARGE]);
    TEST_ASSERT_EQUAL_UINT32(1, stats().down.dropped[IOTC_FWD_DROP_REFUSED]);
}

static void test_a_refused_down_publish_is_counted(void)
{
    lpublish_t lp;

    both_up();
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/valve", "on", 2, 1, 11);
    (void)settle();
    lp = local_publish();
    broker_puback_reason(lp.id, 0x87);
    pump();
    TEST_ASSERT_EQUAL_UINT32(1, stats().down.dropped[IOTC_FWD_DROP_REFUSED]);
    TEST_ASSERT_EQUAL_UINT32(0, stats().down.forwarded);
    TEST_ASSERT_TRUE(local_nothing_more());   /* not sent again */
}

static void test_a_down_buffer_full_of_messages_in_flight_drops_the_new_one(void)
{
    static char big[400];

    memset(big, 'b', sizeof(big));
    both_up();
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/valve", big, sizeof(big), 1, 11);
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/valve", big, sizeof(big), 1, 12);
    (void)settle();
    (void)local_publish();
    (void)local_publish();
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/valve", big, sizeof(big), 1, 13);
    (void)settle();
    TEST_ASSERT_TRUE(local_nothing_more());
    TEST_ASSERT_EQUAL_UINT32(1, stats().down.dropped[IOTC_FWD_DROP_BUFFER_FULL]);
}

static void test_down_in_flight_goes_again_as_new_after_a_lost_local_session(void)
{
    lpublish_t first;
    lpublish_t again;

    both_up();
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/valve", "on", 2, 1, 11);
    (void)settle();
    first = local_publish();
    local_reconnect(CONNACK_NEW, sizeof(CONNACK_NEW));
    again = local_publish();
    TEST_ASSERT_FALSE(again.dup);   /* a new session: a new publish */
    TEST_ASSERT_EQUAL_STRING("on", again.payload);
    (void)first;
    broker_puback(again.id);
    pump();
    TEST_ASSERT_EQUAL_UINT32(1, stats().down.forwarded);
    TEST_ASSERT_EQUAL_UINT32(1, stats().local_sessions_lost);
}

static void test_down_in_flight_that_ran_out_goes_again_with_a_second_left(void)
{
    lpublish_t first;
    lpublish_t again;

    both_up();
    fake_broker_publish_props(&pal, CLOUD_DOWN "cmd/valve", "on", 2, 1, 11, NULL, -1, 1, false);
    (void)settle();
    first = local_publish();
    TEST_ASSERT_EQUAL_INT64(1, first.expiry_s);
    pal.now_ms += 1000U;
    local_reconnect(CONNACK_RESUMED, sizeof(CONNACK_RESUMED));
    again = local_publish();
    TEST_ASSERT_TRUE(again.dup);
    TEST_ASSERT_EQUAL_INT64(1, again.expiry_s);   /* the broker's session expects it */
    TEST_ASSERT_EQUAL_UINT32(0, stats().down.dropped[IOTC_FWD_DROP_EXPIRED]);
}

static void test_up_too_large_or_with_a_bad_target_is_dropped_and_acknowledged(void)
{
    static char body[MAX_MESSAGE];
    char topic[256];

    memset(body, 'x', sizeof(body) - 1U);
    body[MAX_MESSAGE - 10U] = '\0';   /* with the topic's 20 bytes, over max_message */
    both_up();
    broker_publish(1, 7, "cloud/out/sensors/t1", body, false);
    pump();
    TEST_ASSERT_EQUAL_UINT16(7, local_puback());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.dropped[IOTC_FWD_DROP_TOO_LARGE]);

    /* A level so long that the cloud's topic would exceed IOTC_TOPIC_MAX. */
    memcpy(topic, "cloud/out/sensors/", 18);
    memset(&topic[18], 'a', IOTC_TOPIC_MAX);
    topic[18U + IOTC_TOPIC_MAX] = '\0';
    broker_publish(1, 8, topic, "1", false);
    pump();
    TEST_ASSERT_EQUAL_UINT16(8, local_puback());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.dropped[IOTC_FWD_DROP_BAD_TARGET]);
    TEST_ASSERT_TRUE(nothing_more_sent());
}

static void test_retain_is_forwarded_only_when_a_rule_asks(void)
{
    fake_publish_t p;
    lpublish_t lp;

    both_up();
    broker_publish_props(1, 7, "cloud/out/stats/cpu", "0.5", 0x01, NULL, 0);
    broker_publish_props(1, 8, "cloud/out/sensors/t1", "1", 0x01, NULL, 0);
    pump();
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "stats/cpu", p.topic);
    TEST_ASSERT_TRUE(p.retain);
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/t1", p.topic);
    TEST_ASSERT_FALSE(p.retain);   /* FWD-12: its rule doesn't ask */

    fake_broker_publish_retained(&pal, CLOUD_DOWN "cfg/mode", "eco", 3, 1, 11);
    fake_broker_publish_retained(&pal, CLOUD_DOWN "cmd/valve", "on", 2, 1, 12);
    (void)settle();
    lp = local_publish();
    TEST_ASSERT_EQUAL_STRING("cloud/in/cfg/mode", lp.topic);
    TEST_ASSERT_TRUE(lp.retain);
    lp = local_publish();
    TEST_ASSERT_EQUAL_STRING("cloud/in/act/valve", lp.topic);
    TEST_ASSERT_FALSE(lp.retain);
}

/* --- The local connection's failures --------------------------------------------------- */

static void test_a_local_connect_in_progress_completes_or_times_out(void)
{
    open_result = IOTC_PAL_PENDING;
    connected_result = IOTC_PAL_PENDING;
    cloud_up();
    TEST_ASSERT_EQUAL_UINT(1, opens);
    TEST_ASSERT_TRUE(local_nothing_more());
    pal.now_ms += 5000U;   /* OPEN_TIMEOUT_MS */
    (void)settle();
    TEST_ASSERT_EQUAL_STRING("timeout", last_local_why());
    TEST_ASSERT_EQUAL_UINT(1, closes);

    connected_result = 0;
    pal.now_ms += 1000U;   /* the backoff */
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(2, opens);
    pal.now_ms += 10U;
    (void)settle();
    local_up(CONNACK_NEW, sizeof(CONNACK_NEW));
}

static void test_a_socket_error_or_a_malformed_packet_ends_the_local_connection(void)
{
    static const uint8_t malformed[] = { 0x30, 0x02, 0x00, 0x05 };   /* a topic longer than the packet */

    both_up();
    recv_error = IOTC_PAL_ERROR;
    (void)settle();
    TEST_ASSERT_EQUAL_STRING("socket", last_local_why());
    TEST_ASSERT_EQUAL_INT(IOTC_FWD_LOCAL_IDLE, stats().local_state);

    recv_error = 0;
    pal.now_ms += 500U;
    (void)settle();
    local_up(CONNACK_NEW, sizeof(CONNACK_NEW));
    broker_sends(malformed, sizeof(malformed));
    pump();
    TEST_ASSERT_EQUAL_STRING("protocol", last_local_why());
    TEST_ASSERT_EQUAL_INT(IOTC_FWD_LOCAL_IDLE, stats().local_state);
}

static void test_a_local_rule_set_that_cant_work_is_refused_with_why(void)
{
    static const char overlap[] =
        "{\"rules\":["
        "{\"name\":\"a\",\"dir\":\"up\",\"from\":\"x/#\",\"to\":\"a/{#}\"},"
        "{\"name\":\"b\",\"dir\":\"up\",\"from\":\"x/+\",\"to\":\"b/{2}\"}]}";
    iotc_json_t j;
    iotc_fwd_why_t why = IOTC_FWD_WHY_INVALID;
    const char *rule = NULL;

    both_up();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_parse(&j, overlap, strlen(overlap)));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FORMAT, iotc_fwd_set_rules(&fwd, &j, &why, &rule));
    TEST_ASSERT_EQUAL_INT(IOTC_FWD_WHY_OVERLAP, why);
    TEST_ASSERT_NOT_NULL(rule);
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_fwd_set_rules(&fwd, NULL, NULL, NULL));
    /* The rules in use stay. */
    broker_publish(1, 7, "cloud/out/sensors/t1", "1", false);
    pump();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/t1", sent_publish().topic);
}

static void test_the_api_refuses_what_cant_work(void)
{
    iotc_fwd_config_t big = fcfg;
    iotc_fwd_transport_t half = tr;
    iotc_fwd_stats_t st;
    iotc_fwd_rule_stats_t rs[1];

    TEST_ASSERT_EQUAL_size_t(0, iotc_fwd_memory(NULL));
    big.max_rules = IOTC_FWD_RULES_MAX + 1U;
    TEST_ASSERT_EQUAL_size_t(0, iotc_fwd_memory(&big));
    big = fcfg;
    big.max_message = (16U << 20) + 1U;
    TEST_ASSERT_EQUAL_size_t(0, iotc_fwd_memory(&big));
    big = fcfg;
    big.down_buffer = (1U << 30) + 1U;
    TEST_ASSERT_EQUAL_size_t(0, iotc_fwd_memory(&big));

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_fwd_init(NULL, &client, &fcfg, mem, MEM_SIZE));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_fwd_init(&fwd, NULL, &fcfg, mem, MEM_SIZE));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_fwd_init(&fwd, &client, NULL, mem, MEM_SIZE));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_fwd_init(&fwd, &client, &fcfg, NULL, MEM_SIZE));
    big = fcfg;
    big.broker = NULL;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_fwd_init(&fwd, &client, &big, mem, MEM_SIZE));
    big = fcfg;
    big.max_rules = IOTC_FWD_RULES_MAX + 1U;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_fwd_init(&fwd, &client, &big, mem, MEM_SIZE));
    big = fcfg;
    big.max_message = 63;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_fwd_init(&fwd, &client, &big, mem, MEM_SIZE));

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_fwd_init(&fwd, &client, &fcfg, mem, MEM_SIZE));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_fwd_start(NULL, &tr));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_fwd_start(&fwd, NULL));
    half.recv = NULL;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_fwd_start(&fwd, &half));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_fwd_start(&fwd, &tr));
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_fwd_start(&fwd, &tr));   /* once */

    iotc_fwd_stats(NULL, &st);   /* nothing happens */
    iotc_fwd_stats(&fwd, NULL);
    TEST_ASSERT_EQUAL_size_t(0, iotc_fwd_rule_stats(NULL, rs, 1));
    TEST_ASSERT_EQUAL_size_t(0, iotc_fwd_rule_stats(&fwd, NULL, 1));
}

/* Question 2: the cloud's Maximum Packet Size is its word, which a server
 * in an attacker's hands, or one set up wrong, may give. A message within
 * the profile's limit but over it waits for the next connection, while
 * later ones pass it; dropped and acknowledged locally, it would be lost
 * for good. */
static void test_up_larger_than_the_clouds_packet_limit_waits_while_later_ones_pass(void)
{
    static char body[200];
    fake_publish_t p;
    int i;

    memset(body, 'x', sizeof(body) - 1U);
    both_up();
    lose();
    reconnect_max(false, 128);   /* the cloud takes 128-byte packets at most */
    fake_broker_suback(&pal, sent_sub(0x80, CLOUD_DOWN "#"), 1, NULL);
    (void)settle();
    pal.n_log = 0;
    broker_publish(1, 7, "cloud/out/sensors/t1", body, false);
    broker_publish(1, 8, "cloud/out/sensors/t2", "small", false);
    broker_publish(1, 9, "cloud/out/sensors/t3", body, false);
    pump();
    p = sent_publish();
    TEST_ASSERT_EQUAL_MEMORY("small", p.payload, 5);   /* past the one set aside, on another topic */
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT32(0, stats().up.dropped[IOTC_FWD_DROP_TOO_LARGE]);
    TEST_ASSERT_EQUAL_UINT32(2, stats().over_server);
    i = fake_pal_find_log(&pal, "fwd.over_server");
    TEST_ASSERT_TRUE(i >= 0);
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_WARN, pal.log[i < 0 ? 0 : i].e.level);
    TEST_ASSERT_EQUAL_UINT32(sizeof(body) - 1U, fake_pal_log_field(&pal, i, "bytes")->v.u32);
    TEST_ASSERT_EQUAL_UINT32(128, fake_pal_log_field(&pal, i, "limit")->v.u32);
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log_from(&pal, "fwd.over_server", i + 1));   /* once a connection */
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT16(8, local_puback());   /* 7 and 9 still held by the broker */

    /* The next connection takes them: they go, oldest first. */
    lose();
    reconnect(false);
    fake_broker_suback(&pal, sent_sub(0x80, CLOUD_DOWN "#"), 1, NULL);
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_EQUAL_size_t(sizeof(body) - 1U, p.payload_len);
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT16(7, local_puback());
    p = sent_publish();
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT16(9, local_puback());
    TEST_ASSERT_EQUAL_UINT32(3, stats().up.forwarded);
}

/* Question 3: nothing overtakes an older message on its cloud topic. A
 * consumer that takes the latest to arrive as the current value, or the
 * cloud's retained message, would get the older one last: a server that
 * advertises a small limit could plant a stale value. */
static void test_on_one_topic_nothing_overtakes_a_message_set_aside(void)
{
    static char body[200];
    fake_publish_t p;

    memset(body, 'x', sizeof(body) - 1U);
    both_up();
    lose();
    reconnect_max(false, 128);
    fake_broker_suback(&pal, sent_sub(0x80, CLOUD_DOWN "#"), 1, NULL);
    (void)settle();
    broker_publish(1, 7, "cloud/out/sensors/t1", body, false);
    broker_publish(1, 8, "cloud/out/sensors/t1", "newer", false);   /* waits behind it */
    broker_publish(0, 0, "cloud/out/sensors/t1", "q0", false);      /* can't wait: dropped */
    broker_publish(0, 0, "cloud/out/sensors/t2", "other", false);   /* another topic: goes */
    pump();
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/t2", p.topic);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.dropped[IOTC_FWD_DROP_QOS0_STALL]);

    /* The next connection takes them, in their order. */
    lose();
    reconnect(false);
    fake_broker_suback(&pal, sent_sub(0x80, CLOUD_DOWN "#"), 1, NULL);
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_EQUAL_size_t(sizeof(body) - 1U, p.payload_len);
    p = sent_publish();
    TEST_ASSERT_EQUAL_MEMORY("newer", p.payload, 5);
}

/* One set aside whose message expiry runs out while it waits is dropped,
 * as any other that runs out. */
static void test_up_set_aside_for_the_clouds_limit_is_dropped_when_it_expires(void)
{
    static char body[200];
    size_t n;
    const uint8_t *b;

    memset(body, 'x', sizeof(body) - 1U);
    both_up();
    lose();
    reconnect_max(false, 128);
    fake_broker_suback(&pal, sent_sub(0x80, CLOUD_DOWN "#"), 1, NULL);
    (void)settle();
    b = props_bytes(-1, 1, NULL, false, &n);
    broker_publish_props(1, 7, "cloud/out/sensors/t1", body, 0, b, n);
    pump();
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT32(1, stats().over_server);
    pal.now_ms += 1500U;
    pump();
    (void)step();
    (void)settle();
    TEST_ASSERT_EQUAL_UINT16(7, local_puback());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.dropped[IOTC_FWD_DROP_EXPIRED]);
}

#if !IOTC_MQTT_V311   /* MQTT 5's CONNACK only */
/* Both sides connected, the cloud with these limits in its CONNACK. */
static void both_up_limited(const uint8_t *props, size_t n)
{
    after_init = init_fwd;
    connected_with_limits(props, n);
    fake_broker_suback(&pal, sent_sub(0x80, CLOUD_DOWN "#"), 1, NULL);
    (void)settle();
    local_up(CONNACK_NEW, sizeof(CONNACK_NEW));
}

static void test_qos1_up_waits_while_the_cloud_takes_no_qos1_and_goes_when_it_does(void)
{
    static const uint8_t max_qos_0[] = { 0x24, 0x00 };
    fake_publish_t p;
    int i;

    both_up_limited(max_qos_0, sizeof(max_qos_0));
    i = fake_pal_find_log(&pal, "fwd.cloud_limits");
    TEST_ASSERT_TRUE(i >= 0);
    TEST_ASSERT_EQUAL_UINT32(0, fake_pal_log_field(&pal, i, "max_qos")->v.u32);
    broker_publish(1, 7, "cloud/out/sensors/t1", "21.5", false);
    pump();
    n_events = 0;
    unsigned int wakes = pal.wakes;
    for (int k = 0; k < 10; k++) {
        (void)step();
    }
    TEST_ASSERT_EQUAL_UINT(0, count_events(IOTC_EV_PUBLISHED));   /* not tried and failed, again and again */
    TEST_ASSERT_EQUAL_UINT(wakes, pal.wakes);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_TRUE(local_nothing_more());   /* the local broker keeps it too */

    broker_publish(0, 0, "cloud/out/sensors/t2", "1", false);   /* QoS 0 still goes */
    broker_publish(0, 0, "cloud/out/sensors/t1", "2", false);   /* but not past QoS 1 on its topic (question 3) */
    pump();
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/t2", p.topic);
    TEST_ASSERT_EQUAL_UINT8(0, p.qos);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.dropped[IOTC_FWD_DROP_QOS0_STALL]);

    lose();
    pal.now_ms += 300U;
    (void)settle();
    reconnect(false);   /* a cloud that takes QoS 1 */
    (void)settle();
    fake_broker_suback(&pal, sent_sub(0x80, CLOUD_DOWN "#"), 1, NULL);
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/t1", p.topic);
    TEST_ASSERT_EQUAL_UINT8(1, p.qos);
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT16(7, local_puback());
}

/* Question 5: a stall that changes cause keeps each cause's time, and is
 * counted and said by the one that began it. A cloud that takes no QoS 1,
 * then a lost connection, would otherwise all read as the connection's. */
static void test_a_stall_that_changes_cause_keeps_each_causes_time(void)
{
    static const uint8_t max_qos_0[] = { 0x24, 0x00 };
    fake_publish_t p;
    uint32_t total;
    int i;

    both_up_limited(max_qos_0, sizeof(max_qos_0));
    broker_publish(1, 7, "cloud/out/sensors/t1", "21.5", false);
    pump();
    pal.now_ms += 2000U;   /* held: the cloud takes no QoS 1 */
    (void)step();
    lose();
    (void)settle();
    pal.now_ms += 500U;    /* then no connection at all */
    (void)settle();
    reconnect(false);
    (void)settle();
    fake_broker_suback(&pal, sent_sub(0x80, CLOUD_DOWN "#"), 1, NULL);
    (void)settle();
    p = sent_publish();
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT16(7, local_puback());

    TEST_ASSERT_EQUAL_UINT32(1, stats().stalls[IOTC_FWD_STALL_QOS]);   /* what began it */
    TEST_ASSERT_EQUAL_UINT32(0, stats().stalls[IOTC_FWD_STALL_DISCONNECTED]);
    TEST_ASSERT_EQUAL_UINT32(2000, stats().stalled_ms[IOTC_FWD_STALL_QOS]);
    TEST_ASSERT_TRUE(stats().stalled_ms[IOTC_FWD_STALL_DISCONNECTED] >= 500U);   /* and the reconnect's own time */
    i = fake_pal_find_log(&pal, "fwd.stall");
    TEST_ASSERT_TRUE(i >= 0);
    TEST_ASSERT_EQUAL_UINT32(IOTC_FWD_STALL_QOS, fake_pal_log_field(&pal, i, "cause")->v.u32);
    TEST_ASSERT_EQUAL_UINT32(IOTC_FWD_STALL_DISCONNECTED, fake_pal_log_field(&pal, i, "last_cause")->v.u32);
    total = 0;
    for (size_t k = 0; k < IOTC_FWD_STALLS; k++) {
        total += stats().stalled_ms[k];
    }
    TEST_ASSERT_EQUAL_UINT32(fake_pal_log_field(&pal, i, "ms")->v.u32, total);   /* each ms once */
}

/* Question 4: sent without its flag, a retained message would leave the
 * cloud's older one as its topic's value for every new subscriber. A server
 * in an attacker's hands could freeze them so, by advertising Retain
 * Available 0. A retained QoS 1 message waits for a connection that keeps
 * it, others pass it, and its topic waits behind it; QoS 0 can't wait. */
static void test_retained_up_waits_for_a_cloud_that_keeps_it(void)
{
    static const uint8_t no_retain[] = { 0x25, 0x00 };
    fake_publish_t p;
    int i;

    both_up_limited(no_retain, sizeof(no_retain));
    i = fake_pal_find_log(&pal, "fwd.cloud_limits");
    TEST_ASSERT_TRUE(i >= 0);
    TEST_ASSERT_FALSE(fake_pal_log_field(&pal, i, "retain")->v.b);
    broker_publish_props(1, 7, "cloud/out/stats/cpu", "0.5", 0x01, NULL, 0);    /* its rule retains */
    broker_publish_props(1, 8, "cloud/out/stats/cpu", "0.6", 0x01, NULL, 0);    /* waits behind it */
    broker_publish_props(0, 0, "cloud/out/stats/mem", "41", 0x01, NULL, 0);     /* can't wait: dropped */
    broker_publish(1, 9, "cloud/out/sensors/t1", "21.5", false);                /* not retained: goes */
    pump();
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "telemetry/t1", p.topic);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT32(1, stats().no_retain);
    TEST_ASSERT_EQUAL_UINT32(1, stats().up.dropped[IOTC_FWD_DROP_QOS0_STALL]);
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT16(9, local_puback());   /* 7 and 8 still held by the broker */

    /* The next connection keeps retained messages: they go, flagged, in
     * their order. */
    lose();
    pal.now_ms += 300U;
    (void)settle();
    reconnect(false);
    (void)settle();
    fake_broker_suback(&pal, sent_sub(0x80, CLOUD_DOWN "#"), 1, NULL);
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "stats/cpu", p.topic);
    TEST_ASSERT_EQUAL_MEMORY("0.5", p.payload, 3);
    TEST_ASSERT_TRUE(p.retain);
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT16(7, local_puback());
    p = sent_publish();
    TEST_ASSERT_EQUAL_MEMORY("0.6", p.payload, 3);
    TEST_ASSERT_TRUE(p.retain);
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT16(8, local_puback());
    TEST_ASSERT_EQUAL_UINT32(1, stats().no_retain);
}
#endif

static void test_a_failed_send_or_connect_ends_the_local_connection(void)
{
    both_up();
    send_error = IOTC_PAL_CLOSED;
    fake_broker_publish(&pal, CLOUD_DOWN "cmd/valve", "on", 2, 1, 11);   /* something to send */
    (void)settle();
    TEST_ASSERT_EQUAL_STRING("closed", last_local_why());
    TEST_ASSERT_EQUAL_INT(IOTC_FWD_LOCAL_IDLE, stats().local_state);

    send_error = 0;
    open_result = IOTC_PAL_PENDING;
    connected_result = IOTC_PAL_ERROR;   /* refused, say */
    pal.now_ms += 500U;
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(2, opens);
    pal.now_ms += 10U;   /* connected() is asked on the next step */
    (void)settle();
    TEST_ASSERT_EQUAL_STRING("socket", last_local_why());
    open_result = IOTC_PAL_ERROR;        /* fails at once */
    pal.now_ms += 1000U;
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(3, opens);
    open_result = 0;
    pal.now_ms += 2000U;
    (void)settle();
    local_up(CONNACK_NEW, sizeof(CONNACK_NEW));
    TEST_ASSERT_EQUAL_STRING("on", local_publish().payload);   /* QoS 1: kept until the broker has it */
}

/* --- The rules from the cloud ---------------------------------------------------------- */

/* {"rules": [{"to": "t/{#}", "dir": "up", "from": "sensors/#", "name": "tele"}]}, deterministic CBOR. */
static size_t tele_cbor(uint8_t *buf, size_t cap, const char *from)
{
    recon_writer_t w;

    recon_w_init(&w, buf, cap);
    recon_w_head(&w, 5, 1);
    recon_w_text(&w, "rules");
    recon_w_head(&w, 4, 1);
    recon_w_head(&w, 5, 4);
    recon_w_text(&w, "to");
    recon_w_text(&w, "t/{#}");
    recon_w_text(&w, "dir");
    recon_w_text(&w, "up");
    recon_w_text(&w, "from");
    recon_w_text(&w, from);
    recon_w_text(&w, "name");
    recon_w_text(&w, "tele");
    TEST_ASSERT_TRUE(w.ok);
    return w.len;
}

static void test_the_reconciled_domain_checks_applies_and_names_the_set_by_its_hash(void)
{
    static const uint8_t empty[] = { 0xa0 };
    const iotc_recon_domain_t *d;
    iotc_fwd_rule_stats_t rs[2];
    uint8_t content[96];
    uint8_t hash[RECON_HASH_BYTES];
    char hex[2U * RECON_HASH_BYTES + 1U];
    size_t len;

    TEST_ASSERT_EQUAL_INT(PSA_SUCCESS, psa_crypto_init());
    both_up();
    broker_publish(0, 0, "cloud/out/sensors/t1", "1", false);
    pump();
    (void)sent_publish();
    d = iotc_fwd_recon_domain(&fwd);
    TEST_ASSERT_EQUAL_STRING("fwd", d->name);
    TEST_ASSERT_EQUAL_UINT32(1, d->schema);

    /* A rule set the checks refuse, and another schema, aren't valid. */
    len = tele_cbor(content, sizeof(content), "sensors/#/x");
    TEST_ASSERT_FALSE(d->valid(d->ctx, 1, content, len));
    int last = -1;
    for (int i = fake_pal_find_log(&pal, "fwd.rules"); i >= 0; i = fake_pal_find_log_from(&pal, "fwd.rules", i + 1)) {
        last = i;
    }
    TEST_ASSERT_EQUAL_STRING("filter", fake_pal_log_str(&pal, last, "fwd_why"));
    len = tele_cbor(content, sizeof(content), "sensors/#");
    TEST_ASSERT_FALSE(d->valid(d->ctx, 2, content, len));

    TEST_ASSERT_TRUE(d->valid(d->ctx, 1, content, len));
    d->apply(d->ctx, content, len);
    recon_psa_hash(NULL, content, len, hash);
    for (size_t i = 0; i < sizeof(hash); i++) {
        (void)snprintf(&hex[2U * i], 3, "%02x", hash[i]);
    }
    TEST_ASSERT_EQUAL_STRING(hex, stats().version);   /* the hash the cloud has (FWD-30) */
    TEST_ASSERT_EQUAL_size_t(1, iotc_fwd_rule_stats(&fwd, rs, 2));
    TEST_ASSERT_EQUAL_UINT32(1, rs[0].counts.forwarded);   /* "tele" kept its count (FWD-30) */
    broker_publish(0, 0, "cloud/out/sensors/a/b", "1", false);
    pump();
    TEST_ASSERT_EQUAL_STRING(CLOUD_UP "t/a/b", sent_publish().topic);

    /* The empty map: no rules (FWD-31). Content that isn't valid is
     * never applied: the rules in use stay. */
    d->apply(d->ctx, content, 3);   /* cut short */
    TEST_ASSERT_EQUAL_size_t(1, iotc_fwd_rule_stats(&fwd, rs, 2));
    TEST_ASSERT_TRUE(d->valid(d->ctx, 1, empty, sizeof(empty)));
    d->apply(d->ctx, empty, sizeof(empty));
    TEST_ASSERT_EQUAL_size_t(0, iotc_fwd_rule_stats(&fwd, rs, 2));
    TEST_ASSERT_NULL(iotc_fwd_recon_domain(NULL));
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
    start_limit.messages_per_s = IOTC_NO_LIMIT;   /* the forwarder wants both set (FWD-36) */
    start_limit.bytes_per_s = IOTC_NO_LIMIT;
    RUN(test_configurations_that_cant_work_are_refused_with_why);
    RUN(test_a_forwarder_wants_the_devices_limit_set);
    RUN(test_init_subscribes_to_the_down_namespace_and_says_so);
    RUN(test_the_local_connection_subscribes_with_a_new_session);
    RUN(test_a_lost_local_broker_is_tried_again_after_a_backoff);
    RUN(test_qos1_up_is_acknowledged_locally_only_after_the_cloud);
    RUN(test_up_without_a_rule_is_dropped_and_acknowledged_at_once);
    RUN(test_qos1_up_goes_again_after_the_cloud_reconnects);
    RUN(test_qos0_up_is_dropped_while_the_window_is_full);
    {
        static const uint32_t starts[] = { 0x7FFF0000U, 0x80000100U, 0xC0000000U, 0xFFFF0000U };

        for (size_t i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
            start_ms = starts[i];
            RUN(test_qos0_up_goes_whatever_the_clock_says_at_the_start);
        }
    }
    RUN(test_a_window_full_a_month_ago_holds_no_qos0);
    RUN(test_the_registration_gate_is_a_stall);
    RUN(test_the_publish_rate_is_a_stall);
    RUN(test_the_clients_limit_is_a_rate_stall_too);
    RUN(test_qos0_up_over_the_clients_limit_is_dropped_and_counted);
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
    RUN(test_a_refused_up_publish_is_dropped_and_acknowledged_locally);
    RUN(test_an_up_publish_that_runs_out_in_the_clients_session_is_dropped);
    RUN(test_qos0_up_over_the_publish_rate_is_dropped);
    RUN(test_more_than_the_window_from_the_broker_ends_the_local_connection);
    RUN(test_local_pubacks_wait_for_room_in_the_send_buffer);
    RUN(test_down_waits_for_the_brokers_receive_maximum);
    RUN(test_down_messages_the_broker_cant_take_are_dropped);
    RUN(test_a_refused_down_publish_is_counted);
    RUN(test_a_down_buffer_full_of_messages_in_flight_drops_the_new_one);
    RUN(test_down_in_flight_goes_again_as_new_after_a_lost_local_session);
    RUN(test_down_in_flight_that_ran_out_goes_again_with_a_second_left);
    RUN(test_up_too_large_or_with_a_bad_target_is_dropped_and_acknowledged);
    RUN(test_retain_is_forwarded_only_when_a_rule_asks);
    RUN(test_a_local_connect_in_progress_completes_or_times_out);
    RUN(test_a_socket_error_or_a_malformed_packet_ends_the_local_connection);
    RUN(test_a_local_rule_set_that_cant_work_is_refused_with_why);
    RUN(test_the_api_refuses_what_cant_work);
    RUN(test_up_larger_than_the_clouds_packet_limit_waits_while_later_ones_pass);
    RUN(test_on_one_topic_nothing_overtakes_a_message_set_aside);
    RUN(test_up_set_aside_for_the_clouds_limit_is_dropped_when_it_expires);
#if !IOTC_MQTT_V311
    RUN(test_qos1_up_waits_while_the_cloud_takes_no_qos1_and_goes_when_it_does);
    RUN(test_a_stall_that_changes_cause_keeps_each_causes_time);
    RUN(test_retained_up_waits_for_a_cloud_that_keeps_it);
#endif
    RUN(test_a_failed_send_or_connect_ends_the_local_connection);
    RUN(test_the_reconciled_domain_checks_applies_and_names_the_set_by_its_hash);
    RUN(test_a_cloud_receive_maximum_below_the_window_is_logged);
#undef RUN
    return UNITY_END();
}
