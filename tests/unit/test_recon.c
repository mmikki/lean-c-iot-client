/* Configuration reconciliation in the client (docs/config-reconciliation.md):
 * the module on the real core over the fake PAL and the fake broker. The
 * device's behaviour itself is the PoC's to test (poc/config-reconciliation,
 * RECON_DEVICE=c): here, what the module adds, the topics, the storage, the
 * step that sends what a message from the cloud owes, the domains'
 * handlers, the gate and the registration's config section. */
#include <psa/crypto.h>
#include <stdio.h>
#include <string.h>

#include "fixture.h"
#include "iotc/iotc_health_recon.h"
#include "iotc/iotc_recon.h"
#include "iotc/iotc_reg.h"
#include "recon_cbor.h"
#include "transport.h"

#define SERIAL "SX100-000300"
#define FILTER "c2d/" SERIAL "/cfg/#"
#define IN(type) "c2d/" SERIAL "/cfg/" type
#define OUT(type) "d2c/" SERIAL "/cfg/" type
#define RESEND_MS 5000U

static iotc_recon_t recon;
static uint32_t display_schema = 1;   /* the firmware's, for the display domain */
static iotc_recon_config_t rcfg;
static iotc_reg_t reg;

/* The application's domains: what each applied last, and how often. */
typedef struct {
    uint8_t content[RECON_DOMAIN_BYTES];
    size_t len;
    unsigned int applied;
    bool refuse;            /* valid() says no */
} app_domain_t;
static app_domain_t app[2];

static bool valid(void *ctx, uint32_t schema, const uint8_t *content, size_t len)
{
    const app_domain_t *d = ctx;

    (void)schema, (void)content, (void)len;
    return !d->refuse;
}

static void apply(void *ctx, const uint8_t *content, size_t len)
{
    app_domain_t *d = ctx;

    memcpy(d->content, content, len);
    d->len = len;
    d->applied++;
}

/* Schema 1 to 2: the content as it was, as the conversion's example. */
static long convert(void *ctx, uint32_t from, const uint8_t *in, size_t len, uint8_t *out, size_t cap)
{
    (void)ctx;
    if (from != 1U || len > cap) {
        return -1;
    }
    memcpy(out, in, len);
    return (long)len;
}

static const uint8_t level3[] = { 0xa1, 0x65, 'l', 'e', 'v', 'e', 'l', 0x03 };   /* {"level": 3} */
static const uint8_t level5[] = { 0xa1, 0x65, 'l', 'e', 'v', 'e', 'l', 0x05 };   /* {"level": 5} */

static iotc_recon_domain_t domains[2] = {
    { "display", 1, valid, apply, convert, level3, sizeof(level3), &app[0] },
    { "telemetry", 1, valid, apply, NULL, NULL, 0, &app[1] },
};

/* Licences: "ok" is lic-7's. */
static recon_result_t verify(void *ctx, const uint8_t *licence, size_t len, const char *serial, const char *domain,
                             uint64_t now, uint8_t *id, size_t cap, size_t *id_len)
{
    (void)ctx, (void)serial, (void)domain, (void)now;
    if (len != 2U || memcmp(licence, "ok", 2) != 0) {
        return RECON_E_SIGNATURE;
    }
    *id_len = 5;
    memcpy(id, "lic-7", cap < 5U ? cap : 5U);
    return RECON_OK;
}

static uint32_t span_ms;   /* the next start's fallback span, once; 0: the default */
static uint32_t change_every_ms;   /* the same for the time between two changes (CMD-4) */

static void defaults(void)
{
    memset(&recon, 0, sizeof(recon));
    memset(&rcfg, 0, sizeof(rcfg));
    memset(app, 0, sizeof(app));
    domains[0].schema = display_schema;
    rcfg.domains = domains;
    rcfg.n_domains = 2;
    rcfg.verify = verify;
    rcfg.resend_ms = RESEND_MS;
    rcfg.fallback_span_ms = span_ms;
    span_ms = 0;
    rcfg.change_every_ms = change_every_ms;
    change_every_ms = 0;
    cfg.keep_alive_s = 3600;   /* no PINGREQ within any test's time */
    TEST_ASSERT_EQUAL_INT(PSA_SUCCESS, psa_crypto_init());
}

/* The next start has the health report's module too, and its domain, once. */
static bool with_health;
static iotc_health_t health;

static void attach(void)
{
    static iotc_recon_domain_t three[3];

    if (with_health) {
        iotc_health_config_t hcfg;

        with_health = false;
        memset(&hcfg, 0, sizeof(hcfg));
        hcfg.interval_s = 7200;
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_health_init(&health, &client, &hcfg));
        memcpy(three, domains, sizeof(domains));
        three[2] = iotc_health_recon_domain(&health);
        rcfg.domains = three;
        rcfg.n_domains = 3;
    }
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_recon_init(&recon, &client, &rcfg));
}

/* The module's SUBSCRIBE, answered. */
static void suback(void)
{
    fake_broker_suback(&pal, sent_sub(0x80, FILTER), 0, NULL);
    (void)settle();
}

/* The next message the module sent: on d2c/{serial}/cfg/<type>, QoS 0,
 * deterministic CBOR. */
static recon_span_t sent_cbor(const char *topic)
{
    fake_publish_t p = sent_publish();
    recon_span_t s = { p.payload, p.payload_len };

    TEST_ASSERT_EQUAL_STRING(topic, p.topic);
    TEST_ASSERT_EQUAL_UINT8(0, p.qos);
    TEST_ASSERT_TRUE(recon_cbor_check(p.payload, p.payload_len));
    return s;
}

static uint64_t get_uint(recon_span_t map, const char *key)
{
    recon_span_t v;
    uint64_t n = 0;

    TEST_ASSERT_TRUE(recon_cbor_get(map, key, &v));
    TEST_ASSERT_TRUE(recon_cbor_uint(v, &n));
    return n;
}

static recon_span_t get(recon_span_t map, const char *key)
{
    recon_span_t v;

    TEST_ASSERT_TRUE(recon_cbor_get(map, key, &v));
    return v;
}

/* A report's entry for a domain. */
static recon_span_t entry(recon_span_t report, const char *domain)
{
    return get(get(report, "domains"), domain);
}

/* The cloud's message, in CBOR. */
static void from_cloud(const char *topic, const recon_writer_t *w)
{
    TEST_ASSERT_TRUE(w->ok);
    fake_broker_publish(&pal, topic, w->buf, w->len, 0, 0);
    (void)settle();
}

/* The cloud's acknowledgement of seq, of the device's life or another. */
static void ack_of(const char *topic, uint64_t seq, uint64_t life)
{
    uint8_t buf[32];
    recon_writer_t w;

    recon_w_init(&w, buf, sizeof(buf));
    recon_w_head(&w, 5, 3);
    recon_w_text(&w, "v");
    recon_w_uint(&w, 1);
    recon_w_text(&w, "seq");
    recon_w_uint(&w, seq);
    recon_w_text(&w, "life");
    recon_w_uint(&w, life);
    from_cloud(topic, &w);
}

static void ack(const char *topic, uint64_t seq)
{
    ack_of(topic, seq, recon.dev.counts.life);
}

static void change_of(const char *domain, uint64_t n, uint64_t en, uint64_t ee, const uint8_t *content,
                      size_t len);

/* A change to display, for the counts (n, e) the cloud expects. */
static void change(uint64_t n, uint64_t en, uint64_t ee, const uint8_t *content, size_t len)
{
    change_of("display", n, en, ee, content, len);
}

/* A change to domain. */
static void change_of(const char *domain, uint64_t n, uint64_t en, uint64_t ee, const uint8_t *content,
                      size_t len)
{
    uint8_t buf[128];
    recon_writer_t w;

    recon_w_init(&w, buf, sizeof(buf));
    recon_w_head(&w, 5, 6);   /* v, n, domain, expect, schema, content: CBOR's key order */
    recon_w_text(&w, "n");
    recon_w_uint(&w, n);
    recon_w_text(&w, "v");
    recon_w_uint(&w, 1);
    recon_w_text(&w, "domain");
    recon_w_text(&w, domain);
    recon_w_text(&w, "expect");
    recon_w_head(&w, 4, 2);
    recon_w_uint(&w, en);
    recon_w_uint(&w, ee);
    recon_w_text(&w, "schema");
    recon_w_uint(&w, 1);
    recon_w_text(&w, "content");
    recon_w_bytes(&w, RECON_CBOR_BSTR, content, len);
    from_cloud(IN("change"), &w);
}

static recon_result_t licensed_edit(const char *domain, const uint8_t *content, size_t len);

/* The last logged event with this name, or -1. */
static int last_log(const char *event)
{
    int found = -1;
    int i = -1;
    while ((i = fake_pal_find_log_from(&pal, event, i + 1)) >= 0) {
        found = i;
    }
    return found;
}

/* The level of logged event i, or -1 if there is none. */
static int log_level(int i)
{
    return i >= 0 && i < (int)pal.n_log ? (int)pal.log[i].e.level : -1;
}

static uint32_t log_u32(int i, const char *key)
{
    const iotc_log_field_t *f = fake_pal_log_field(&pal, i, key);

    if (f == NULL) {
        TEST_FAIL_MESSAGE(key);
        return 0;
    }
    return f->v.u32;
}

/* Connected, subscribed, and the full report read. */
static recon_span_t online_report(void)
{
    defaults();
    after_init = attach;
    connected();
    suback();
    recon_span_t report = sent_cbor(OUT("state"));
    recon_span_t full = get(report, "full");
    TEST_ASSERT_EQUAL_UINT8(0xf5, full.p[0]);   /* true */
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_ONLINE, iotc_recon_state(&recon));
    return report;
}

/* The same: the full report's number. */
static uint64_t online(void)
{
    return get_uint(online_report(), "seq");
}

/* --- Starting -------------------------------------------------------------------------- */

static void test_a_new_device_starts_each_domain_from_its_initial_content_and_applies_it(void)
{
    size_t len = 0;

    defaults();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_recon_init(&recon, &client, &rcfg));
    TEST_ASSERT_EQUAL_UINT(1, app[0].applied);
    TEST_ASSERT_EQUAL_MEMORY(level3, app[0].content, sizeof(level3));
    TEST_ASSERT_EQUAL_UINT(1, app[1].applied);
    TEST_ASSERT_EQUAL_size_t(1, app[1].len);
    TEST_ASSERT_EQUAL_HEX8(0xa0, app[1].content[0]);   /* the empty map (2.4) */
    /* Records in the PAL's storage: the counters, and each domain's, the
     * client's own two and the application's. */
    TEST_ASSERT_NOT_NULL(fake_pal_record(&pal, "recon_c", &len));
    TEST_ASSERT_NOT_NULL(fake_pal_record(&pal, "recon_d0", &len));
    TEST_ASSERT_NOT_NULL(fake_pal_record(&pal, "recon_d3", &len));
    TEST_ASSERT_NULL(fake_pal_record(&pal, "recon_d4", &len));
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_OFFLINE, iotc_recon_state(&recon));
    int started = last_log("recon.started");
    TEST_ASSERT_EQUAL_UINT32(4, log_u32(started, "domains"));
    /* Each domain applied before it says it started: the client's own
     * first, at the empty map, then the application's. */
    static const char *const order[] = { "debug", "mqtt", "display", "telemetry" };
    int applied = -1;
    for (size_t i = 0; i < 4U; i++) {
        applied = fake_pal_find_log_from(&pal, "recon.applied", applied + 1);
        TEST_ASSERT_TRUE(applied >= 0 && applied < started);
        TEST_ASSERT_EQUAL_STRING(order[i], fake_pal_log_str(&pal, applied, "domain"));
        TEST_ASSERT_EQUAL_UINT32(i == 2U ? sizeof(level3) : 1U, log_u32(applied, "bytes"));
    }
}

static void test_a_configuration_that_cant_work_is_refused(void)
{
    static const iotc_recon_domain_t bad_name[1] = { { "Debug", 1, NULL, apply, NULL, NULL, 0, &app[0] } };
    static const iotc_recon_domain_t no_apply[1] = { { "display", 1, NULL, NULL, NULL, NULL, 0, &app[0] } };
    static const iotc_recon_domain_t own_name[1] = { { "mqtt", 1, NULL, apply, NULL, NULL, 0, &app[0] } };
    static const iotc_recon_domain_t twice[2] = {
        { "display", 1, NULL, apply, NULL, NULL, 0, &app[0] },
        { "display", 1, NULL, apply, NULL, NULL, 0, &app[1] },
    };

    defaults();
    memset(&client, 0, sizeof(client));   /* not the last test's */
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_recon_init(NULL, &client, &rcfg));
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_recon_init(&recon, &client, &rcfg));   /* before iotc_init() */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    rcfg.domains = bad_name;
    rcfg.n_domains = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_recon_init(&recon, &client, &rcfg));
    rcfg.domains = no_apply;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_recon_init(&recon, &client, &rcfg));
    rcfg.domains = own_name;   /* the client's own */
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_recon_init(&recon, &client, &rcfg));
    rcfg.n_domains = RECON_MAX_DOMAINS - RECON_OWN_DOMAINS + 1U;   /* more than the room left */
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_recon_init(&recon, &client, &rcfg));
    rcfg.domains = twice;
    rcfg.n_domains = 2;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_recon_init(&recon, &client, &rcfg));
    TEST_ASSERT_EQUAL_STRING("config", fake_pal_log_str(&pal, last_log("recon.failed"), "recon_why"));
    rcfg.domains = domains;
    rcfg.resend_ms = 0x80000000U;   /* past what the clock's arithmetic takes */
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_recon_init(&recon, &client, &rcfg));
    rcfg.resend_ms = RESEND_MS;
    rcfg.fallback_span_ms = 0x80000000U;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_recon_init(&recon, &client, &rcfg));
    rcfg.fallback_span_ms = 0;
    rcfg.storage_retry_ms = IOTC_RECON_STORAGE_MAX_MS + 1U;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_recon_init(&recon, &client, &rcfg));
    rcfg.storage_retry_ms = 0;
    rcfg.change_every_ms = RECON_CHANGE_EVERY_S * 1000U + 1U;   /* only shorter, for tests */
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_recon_init(&recon, &client, &rcfg));
    rcfg.change_every_ms = 0;
    app[0].refuse = true;   /* the initial content isn't valid in its schema */
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_recon_init(&recon, &client, &rcfg));
    TEST_ASSERT_EQUAL_STRING("initial", fake_pal_log_str(&pal, last_log("recon.failed"), "recon_why"));
    TEST_ASSERT_EQUAL_STRING("display", fake_pal_log_str(&pal, last_log("recon.refused"), "domain"));
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log(&pal, "recon.started"));
}

/* The device can still be reached: it isn't the start that fails. */
static void test_without_storage_it_starts_from_the_initial_contents_and_says_so(void)
{
    defaults();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    pal.store.none = true;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_recon_init(&recon, &client, &rcfg));
    TEST_ASSERT_EQUAL_UINT(1, app[0].applied);
    TEST_ASSERT_EQUAL_MEMORY(level3, app[0].content, sizeof(level3));
    TEST_ASSERT_EQUAL_UINT(1, app[1].applied);
    TEST_ASSERT_EQUAL_HEX8(0xa0, app[1].content[0]);
    int said = last_log("recon.failed");
    TEST_ASSERT_EQUAL_STRING("storage", fake_pal_log_str(&pal, said, "recon_why"));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_ERROR, log_level(said));
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log(&pal, "recon.started"));
}

static void test_topics_or_messages_over_the_profile_s_limits_fail_at_start(void)
{
    /* Topics of at most 24 bytes; then messages of at most 64. */
    static const iotc_profile_t short_topics = { 24, 7, 128, 0, UINT16_MAX, 4096, NULL, 0 };
    static const iotc_profile_t small_payloads = { 256, 7, 128, 0, UINT16_MAX, 64, NULL, 0 };

    defaults();
    cfg.profile = &short_topics;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_recon_init(&recon, &client, &rcfg));
    TEST_ASSERT_EQUAL_STRING("too_large", fake_pal_log_str(&pal, last_log("recon.failed"), "recon_why"));
    defaults();
    cfg.profile = &small_payloads;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_recon_init(&recon, &client, &rcfg));
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log(&pal, "recon.started"));
}

static void test_a_start_takes_the_default_resend_time_and_a_life_without_a_random_source(void)
{
    defaults();
    rcfg.resend_ms = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    pal.random_fails = true;   /* the device takes a life of 1 */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_recon_init(&recon, &client, &rcfg));
    TEST_ASSERT_EQUAL_UINT32(IOTC_RECON_RESEND_MS, recon.cfg.resend_ms);
    TEST_ASSERT_EQUAL_UINT32(IOTC_MQTT_FALLBACK_SPAN_MS, recon.cfg.fallback_span_ms);
    TEST_ASSERT_EQUAL_UINT32(1, recon.dev.counts.life);
}

/* --- Reporting --------------------------------------------------------------------------- */

#if !IOTC_MQTT_V311   /* MQTT 5's CONNACK only */
/* MQTT-11: cfg/# over the server's limit can't pass on that connection:
 * said once, not asked again on it, and tried on the next. */
static void test_a_subscription_over_the_servers_limit_is_said_once(void)
{
    fake_packet_t k;

    defaults();
    after_init = attach;
    connected();
    suback();
    (void)sent_cbor(OUT("state"));
    lose();
    reconnect_max(false, 20);   /* a SUBSCRIBE larger than the server takes */
    int said = last_log("recon.failed");
    TEST_ASSERT_EQUAL_STRING("server_too_small", fake_pal_log_str(&pal, said, "recon_why"));
    for (int i = 0; i < 6; i++) {
        pal.now_ms += RESEND_MS;
        (void)settle();
    }
    TEST_ASSERT_FALSE(fake_broker_next(&pal, &sent_pos, &k));   /* nothing asked for again */
    TEST_ASSERT_EQUAL_INT(said, last_log("recon.failed"));      /* nor said again */
    lose();
    reconnect(false);
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_SUBSCRIBING, iotc_recon_state(&recon));
}

static void test_a_server_without_wildcards_gets_no_configuration_said_once(void)
{
    static const uint8_t no_wildcards[] = { 0x28, 0x00 };
    fake_packet_t k;

    defaults();
    after_init = attach;
    connected_with_limits(no_wildcards, sizeof(no_wildcards));
    TEST_ASSERT_EQUAL_STRING("no_wildcards", fake_pal_log_str(&pal, last_log("recon.failed"), "recon_why"));
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_OFFLINE, iotc_recon_state(&recon));
    TEST_ASSERT_TRUE(nothing_more_sent());   /* no SUBSCRIBE */
    unsigned int logs = pal.n_log;
    for (int i = 0; i < 6; i++) {
        pal.now_ms += RESEND_MS;
        (void)settle();
    }
    TEST_ASSERT_FALSE(fake_broker_next(&pal, &sent_pos, &k));   /* nothing asked for again */
    TEST_ASSERT_EQUAL_UINT(logs, pal.n_log);                    /* nor said again */
    lose();
    reconnect(false);   /* a server that takes them */
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_SUBSCRIBING, iotc_recon_state(&recon));
    suback();
    (void)sent_cbor(OUT("state"));
}
#endif

/* MQTT-11: cfg/#, not allowed by the server's CONNACK, can't pass on that
 * connection: said once, and asked for only on the next. */
static void test_a_subscription_the_server_doesnt_allow_is_said_once(void)
{
    fake_packet_t k;

    defaults();
    after_init = attach;
    connected();
    sub_failed_in_client(&recon.m, &recon.sub, IOTC_FAIL_NOT_ALLOWED);
    int said = last_log("recon.failed");
    TEST_ASSERT_EQUAL_STRING("not_allowed", fake_pal_log_str(&pal, said, "recon_why"));
    suback();   /* the SUBSCRIBE already sent, answered: this test's own doing */
    (void)fake_broker_next(&pal, &sent_pos, &k);
    for (int i = 0; i < 6; i++) {
        pal.now_ms += RESEND_MS;
        (void)settle();
    }
    TEST_ASSERT_EQUAL_INT(said, last_log("recon.failed"));   /* said once */
}

#if !IOTC_MQTT_V311   /* MQTT 5's CONNACK only */
static void test_a_report_larger_than_the_server_takes_stays_owed_and_is_tried_at_its_resend_time(void)
{
    static const uint8_t max_64[] = { 0x27, 0x00, 0x00, 0x00, 0x40 };   /* the full report is larger */
    fake_packet_t k;

    defaults();
    after_init = attach;
    connected_with_limits(max_64, sizeof(max_64));
    suback();
    unsigned int tries = 0;
    for (int i = 0; i < 100; i++) {
        pal.now_ms += 100U;
        (void)settle();
    }
    for (unsigned int i = 0; i < pal.n_log; i++) {
        int at = fake_pal_find_log_from(&pal, "recon.sent", (int)i);
        if (at == (int)i) {
            tries++;
            TEST_ASSERT_FALSE(fake_pal_log_field(&pal, at, "queued")->v.b);
        }
    }
    TEST_ASSERT_FALSE(fake_broker_next(&pal, &sent_pos, &k));   /* nothing sent, nothing cut down */
    TEST_ASSERT_TRUE(tries >= 2U && tries <= 10000U / RESEND_MS + 1U);   /* at its resend time, not at once */

    /* CLOUD-8: said once on the connection, however often it is tried. */
    int said = fake_pal_find_log(&pal, "recon.failed");
    TEST_ASSERT_TRUE(said >= 0);
    TEST_ASSERT_EQUAL_STRING("server_too_small", fake_pal_log_str(&pal, said, "recon_why"));
    TEST_ASSERT_EQUAL_UINT32(64, fake_pal_log_field(&pal, said, "limit")->v.u32);
    TEST_ASSERT_TRUE(fake_pal_log_field(&pal, said, "bytes")->v.u32 > 0U);
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log_from(&pal, "recon.failed", said + 1));

    /* And again on the next, which is as small: nothing kept from the last. */
    lose();
    reconnect_max(false, 64);
    suback();
    TEST_ASSERT_TRUE(fake_pal_find_log_from(&pal, "recon.failed", said + 1) > said);
}
#endif

static void test_connected_and_subscribed_it_sends_its_full_report(void)
{
    defaults();
    after_init = attach;
    connected();
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_SUBSCRIBING, iotc_recon_state(&recon));
    suback();
    recon_span_t report = sent_cbor(OUT("state"));
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(report, "v"));
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(report, "display"), "schema"));
    TEST_ASSERT_EQUAL_UINT64(0, get_uint(entry(report, "display"), "n"));
    TEST_ASSERT_EQUAL_UINT64(0, get_uint(entry(report, "telemetry"), "e"));
    TEST_ASSERT_TRUE(nothing_more_sent());
    int subscribing = fake_pal_find_log(&pal, "recon.state");
    TEST_ASSERT_EQUAL_STRING("subscribing", fake_pal_log_str(&pal, subscribing, "recon_state"));
    TEST_ASSERT_EQUAL_STRING("online", fake_pal_log_str(&pal, last_log("recon.state"), "recon_state"));
    int logged = last_log("recon.sent");
    TEST_ASSERT_EQUAL_STRING("state", fake_pal_log_str(&pal, logged, "msg"));
    TEST_ASSERT_EQUAL_UINT32(report.len, log_u32(logged, "bytes"));
    const iotc_log_field_t *queued = fake_pal_log_field(&pal, logged, "queued");
    TEST_ASSERT_TRUE(queued != NULL && queued->type == IOTC_FIELD_BOOL && queued->v.b);
}

static void test_a_report_is_resent_until_acknowledged(void)
{
    uint64_t seq = online();

    pal.now_ms += RESEND_MS;
    (void)settle();
    uint64_t again = get_uint(sent_cbor(OUT("state")), "seq");
    TEST_ASSERT_TRUE(again > seq);   /* numbered anew */
    ack(IN("state/ack"), again);
    pal.now_ms += RESEND_MS;
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());
}

static void test_a_lost_connection_takes_it_offline_and_the_next_one_reports_in_full(void)
{
    uint64_t seq = online();

    lose();
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_OFFLINE, iotc_recon_state(&recon));
    TEST_ASSERT_EQUAL_STRING("offline", fake_pal_log_str(&pal, last_log("recon.state"), "recon_state"));
    reconnect(false);
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_SUBSCRIBING, iotc_recon_state(&recon));
    suback();
    recon_span_t report = sent_cbor(OUT("state"));
    TEST_ASSERT_EQUAL_UINT8(0xf5, get(report, "full").p[0]);
    TEST_ASSERT_TRUE(get_uint(report, "seq") > seq);
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_ONLINE, iotc_recon_state(&recon));
}

static void test_a_refused_subscription_is_asked_for_again_after_the_resend_time(void)
{
    defaults();
    after_init = attach;
    connected();
    fake_broker_suback(&pal, sent_sub(0x80, FILTER), 0x87, NULL);   /* not authorized */
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_SUBSCRIBING, iotc_recon_state(&recon));
    TEST_ASSERT_TRUE(nothing_more_sent());   /* no report: the cloud's answers couldn't come */
    pal.now_ms += RESEND_MS - 1U;
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());
    pal.now_ms += 1U;
    (void)settle();   /* the module asks again: the SUBSCRIBE, in the step its wake brings */
    suback();
    (void)sent_cbor(OUT("state"));
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_ONLINE, iotc_recon_state(&recon));
}

static void test_a_report_with_no_room_to_go_is_sent_once_there_is(void)
{
    uint64_t seq = online();

    pal.send_blocked = true;
    while (iotc_transport_tx_room(&client.net) >= 64U) {   /* no room for a report */
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
        (void)settle();
    }
    pal.now_ms += RESEND_MS;
    (void)settle();
    int refused = last_log("recon.sent");
    const iotc_log_field_t *queued = fake_pal_log_field(&pal, refused, "queued");
    TEST_ASSERT_TRUE(queued != NULL && !queued->v.b);
    pal.send_blocked = false;
    (void)settle();
    pal.now_ms += 100U;   /* the retry */
    (void)settle();
    fake_publish_t p;
    do {
        p = sent_publish();   /* the application's, then the report */
    } while (strcmp(p.topic, OUT("state")) != 0);
    recon_span_t report = { p.payload, p.payload_len };
    TEST_ASSERT_TRUE(get_uint(report, "seq") > seq);
}

static void test_a_change_is_applied_and_answered_in_the_step_that_read_it(void)
{
    uint64_t seq = online();

    ack(IN("state/ack"), seq);
    change(1, 0, 0, level5, sizeof(level5));
    TEST_ASSERT_EQUAL_UINT(2, app[0].applied);
    TEST_ASSERT_EQUAL_MEMORY(level5, app[0].content, sizeof(level5));
    recon_span_t report = sent_cbor(OUT("state"));
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(report, "display"), "n"));
    TEST_ASSERT_FALSE(recon_cbor_get(get(report, "domains"), "telemetry", &report));   /* only the one changed */
    TEST_ASSERT_EQUAL_STRING("change", fake_pal_log_str(&pal, last_log("recon.received"), "msg"));
    int applied = last_log("recon.applied");
    TEST_ASSERT_EQUAL_STRING("display", fake_pal_log_str(&pal, applied, "domain"));
    TEST_ASSERT_EQUAL_UINT32(1, log_u32(applied, "schema"));
    TEST_ASSERT_EQUAL_UINT32(sizeof(level5), log_u32(applied, "bytes"));
}

static void test_a_change_for_another_state_is_answered_with_the_state_and_not_applied(void)
{
    (void)online();
    change(1, 4, 0, level5, sizeof(level5));   /* made for n = 4 */
    TEST_ASSERT_EQUAL_UINT(1, app[0].applied);
    recon_span_t report = sent_cbor(OUT("state"));
    TEST_ASSERT_EQUAL_UINT64(0, get_uint(entry(report, "display"), "n"));
}

static void test_a_content_the_application_refuses_is_rejected(void)
{
    (void)online();
    app[0].refuse = true;
    change(1, 0, 0, level5, sizeof(level5));
    TEST_ASSERT_EQUAL_UINT(1, app[0].applied);
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(sent_cbor(OUT("state")), "rejected"));
    TEST_ASSERT_EQUAL_STRING("display", fake_pal_log_str(&pal, last_log("recon.refused"), "domain"));
    TEST_ASSERT_EQUAL_STRING("app", fake_pal_log_str(&pal, last_log("recon.refused"), "recon_why"));
}

static void test_a_content_rejected_before_the_application_sees_it_is_logged_with_why(void)
{
    static uint8_t large[RECON_DOMAIN_BYTES + 1];
    static const uint8_t not_minimal[] = { 0xa1, 0x65, 'l', 'e', 'v', 'e', 'l', 0x18, 0x05 };   /* 5 in two bytes */

    (void)online();
    change(1, 0, 0, not_minimal, sizeof(not_minimal));
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(sent_cbor(OUT("state")), "rejected"));
    int refused = last_log("recon.refused");
    TEST_ASSERT_EQUAL_STRING("invalid", fake_pal_log_str(&pal, refused, "recon_why"));
    TEST_ASSERT_EQUAL_STRING("display", fake_pal_log_str(&pal, refused, "domain"));
    TEST_ASSERT_EQUAL_UINT32(sizeof(not_minimal), log_u32(refused, "bytes"));

    memset(large, 0xa0, sizeof(large));   /* its size is what counts */
    TEST_ASSERT_EQUAL_INT(RECON_E_INVALID, licensed_edit("display", large, sizeof(large)));
    refused = last_log("recon.refused");
    TEST_ASSERT_EQUAL_STRING("too_large", fake_pal_log_str(&pal, refused, "recon_why"));
    TEST_ASSERT_EQUAL_UINT32(sizeof(large), log_u32(refused, "bytes"));
    TEST_ASSERT_EQUAL_UINT(1, app[0].applied);   /* the initial content only */
}

/* --- The device's life (design, 2.3) ----------------------------------------------------- */

static uint64_t life_of(recon_span_t report)
{
    return get_uint(report, "life");
}

static void test_reports_carry_the_life_and_an_acknowledgement_of_another_clears_nothing(void)
{
    recon_span_t report = online_report();
    uint64_t life = life_of(report);

    TEST_ASSERT_NOT_EQUAL_UINT64(0, life);
    TEST_ASSERT_EQUAL_UINT64(recon.dev.counts.life, life);
    ack_of(IN("state/ack"), get_uint(report, "seq"), life + 1U);   /* a late copy from a life before */
    pal.now_ms += RESEND_MS;
    (void)settle();
    report = sent_cbor(OUT("state"));   /* still owed */
    TEST_ASSERT_EQUAL_UINT64(life, life_of(report));
    ack(IN("state/ack"), get_uint(report, "seq"));
    pal.now_ms += RESEND_MS;
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());
}

static void test_a_fetch_is_answered_with_the_content(void)
{
    uint8_t hash[32];
    size_t n = 0;
    uint8_t buf[64];
    recon_writer_t w;

    (void)online();
    TEST_ASSERT_EQUAL_INT(PSA_SUCCESS, psa_hash_compute(PSA_ALG_SHA_256, level3, sizeof(level3), hash, sizeof(hash),
                                                        &n));
    recon_w_init(&w, buf, sizeof(buf));
    recon_w_head(&w, 5, 3);
    recon_w_text(&w, "v");
    recon_w_uint(&w, 1);
    recon_w_text(&w, "hash");
    recon_w_bytes(&w, RECON_CBOR_BSTR, hash, RECON_HASH_BYTES);
    recon_w_text(&w, "domain");
    recon_w_text(&w, "display");
    from_cloud(IN("fetch"), &w);
    recon_span_t content = sent_cbor(OUT("content"));
    recon_span_t bytes;
    TEST_ASSERT_TRUE(recon_cbor_bytes(get(content, "content"), RECON_CBOR_BSTR, &bytes));
    TEST_ASSERT_EQUAL_size_t(sizeof(level3), bytes.len);
    TEST_ASSERT_EQUAL_MEMORY(level3, bytes.p, sizeof(level3));
}

static void test_messages_of_unknown_types_and_before_the_full_report_are_ignored(void)
{
    defaults();
    after_init = attach;
    connected();
    change(1, 0, 0, level5, sizeof(level5));   /* subscribing: not yet reporting */
    TEST_ASSERT_EQUAL_UINT(1, app[0].applied);
    suback();
    (void)sent_cbor(OUT("state"));
    fake_broker_publish(&pal, IN("later"), "x", 1, 0, 0);
    fake_broker_publish(&pal, IN("change"), "not cbor", 8, 0, 0);
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());
    int i = fake_pal_find_log(&pal, "recon.ignored");
    TEST_ASSERT_EQUAL_STRING("not_online", fake_pal_log_str(&pal, i, "recon_why"));
    i = fake_pal_find_log_from(&pal, "recon.ignored", i + 1);
    TEST_ASSERT_EQUAL_STRING("type", fake_pal_log_str(&pal, i, "recon_why"));
    i = fake_pal_find_log_from(&pal, "recon.ignored", i + 1);
    TEST_ASSERT_EQUAL_STRING("invalid", fake_pal_log_str(&pal, i, "recon_why"));
}

/* --- How often (CMD-4; api-design.md, section 62) ----------------------------------------------- */

#define CHANGE_MS (RECON_CHANGE_EVERY_S * 1000U)
#define ANSWER_MS (RECON_ANSWER_EVERY_S * 1000U)

static const uint8_t off[] = { 0xa0 };

/* What the client has sent since, read: how many messages. The last report
 * is acknowledged, so it doesn't come again. */
static unsigned int drain(void)
{
    unsigned int n = 0;
    uint64_t seq = 0;

    while (!nothing_more_sent()) {
        fake_publish_t p = sent_publish();
        recon_span_t s = { p.payload, p.payload_len };

        if (strcmp(p.topic, OUT("state")) == 0) {
            seq = get_uint(s, "seq");
        }
        n++;
    }
    if (seq != 0U) {
        ack(IN("state/ack"), seq);
    }
    pal.rx_len = pal.rx_pos = 0;   /* room for more, both ways */
    pal.tx_len = sent_pos = 0;
    return n;
}

/* Changes n to last of display, each made for the state before it, its
 * content another each time: how many of them were applied. */
static unsigned int changes(uint64_t n, uint64_t last)
{
    unsigned int before = app[0].applied;

    for (; n <= last; n++) {
        const uint8_t *content = n % 2U != 0U ? level5 : level3;

        change(n, n - 1U, 0, content, sizeof(level3));
        (void)drain();
    }
    return app[0].applied - before;
}

/* The events recon.ignored with too_often. */
static unsigned int said_too_often(const char *domain)
{
    unsigned int n = 0;

    for (int i = fake_pal_find_log(&pal, "recon.ignored"); i >= 0;
         i = fake_pal_find_log_from(&pal, "recon.ignored", i + 1)) {
        if (strcmp(fake_pal_log_str(&pal, i, "recon_why"), "too_often") == 0) {
            TEST_ASSERT_EQUAL_STRING(domain, fake_pal_log_str(&pal, i, "domain"));
            n++;
        }
    }
    return n;
}

/* Connected, and every change of display used up. */
static void used_up(void)
{
    (void)online();
    (void)drain();
    TEST_ASSERT_EQUAL_UINT(RECON_CHANGES, changes(1, RECON_CHANGES));
    pal.n_log = 0;
}

static void test_20_changes_at_once_are_taken_and_then_one_each_10_minutes(void)
{
    const uint64_t n = RECON_CHANGES + 1U;
    size_t len = 0;

    TEST_ASSERT_EQUAL_UINT(20, RECON_CHANGES);
    TEST_ASSERT_EQUAL_UINT32(600000, CHANGE_MS);
    used_up();
    unsigned int writes = pal.store.writes;

    TEST_ASSERT_EQUAL_UINT(0, changes(n, n));
    TEST_ASSERT_EQUAL_UINT(writes, pal.store.writes);
    TEST_ASSERT_NOT_NULL(fake_pal_record(&pal, "recon_d2", &len));
    TEST_ASSERT_EQUAL_UINT(1, said_too_often("display"));

    change_of("telemetry", 1, 0, 0, level5, sizeof(level5));   /* another domain has its own */
    TEST_ASSERT_EQUAL_UINT(2, app[1].applied);

    pal.now_ms = recon.change_ms + CHANGE_MS - 1U;
    TEST_ASSERT_EQUAL_UINT(0, changes(n, n));
    pal.now_ms += 1U;
    TEST_ASSERT_EQUAL_UINT(1, changes(n, n));      /* the same, sent again */
    TEST_ASSERT_EQUAL_UINT(0, changes(n + 1U, n + 1U));
    pal.now_ms += CHANGE_MS;
    TEST_ASSERT_EQUAL_UINT(1, changes(n + 1U, n + 1U));
}

/* Changes of display for 4 s, 40 tries, from the one after *done: how many
 * are taken. */
static unsigned int burst_of_changes(uint64_t *done)
{
    unsigned int n = 0;

    for (unsigned int i = 0; i < 40U; i++) {
        n += changes(*done + n + 1U, *done + n + 1U);
        pal.now_ms += 100U;
    }
    *done += n;
    return n;
}

/* The wait for the next begins with the first of the 20, wherever a period
 * of the device's own clock would end: else one more could slip in. */
static void test_a_burst_gets_20_changes_whenever_it_comes(void)
{
    const uint32_t every_ms = 50000;               /* so that all 20 are saved up again before a ping */
    uint64_t done = 0;

    change_every_ms = every_ms;
    (void)online();
    (void)drain();
    for (uint32_t i = 0; i < 25U; i++) {
        pal.now_ms += (RECON_CHANGES * every_ms) + (i * 2000U);
        (void)settle();
        TEST_ASSERT_EQUAL_UINT(RECON_CHANGES, burst_of_changes(&done));
        pal.now_ms += every_ms - 4000U - 1U;
        TEST_ASSERT_EQUAL_UINT(0, changes(done + 1U, done + 1U));
        pal.now_ms += 1U;
        TEST_ASSERT_EQUAL_UINT(1, changes(done + 1U, done + 1U));
        done++;
    }
}

/* All domains share one time, to spare RAM. So while another one waits, one
 * more can slip in, and never two. */
static void test_a_burst_gets_one_more_at_most_while_another_domain_waits(void)
{
    uint64_t done = 0;

    (void)online();
    (void)drain();
    change_of("telemetry", 1, 0, 0, level5, sizeof(level5));
    pal.now_ms += CHANGE_MS - 2000U;
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(RECON_CHANGES + 1U, burst_of_changes(&done));
    pal.now_ms += CHANGE_MS - 2000U - 1U;
    TEST_ASSERT_EQUAL_UINT(0, changes(done + 1U, done + 1U));
    pal.now_ms += 1U;
    TEST_ASSERT_EQUAL_UINT(1, changes(done + 1U, done + 1U));
}

static void test_no_more_than_20_are_saved_up(void)
{
    change_every_ms = 1000;
    used_up();
    pal.now_ms += 100U * 1000U;
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(RECON_CHANGES, changes(RECON_CHANGES + 1U, 2U * RECON_CHANGES + 1U));
}

/* More periods than the counts could take, after weeks without a step. */
static void test_a_very_long_time_saves_up_no_more_and_no_less(void)
{
    change_every_ms = 1;
    used_up();
    pal.now_ms += 0xC0000000U;
    (void)settle();
    pal.tx_len = sent_pos = 0;                     /* a ping */
    TEST_ASSERT_EQUAL_UINT(RECON_CHANGES, changes(RECON_CHANGES + 1U, 2U * RECON_CHANGES + 1U));
}

/* A way to off that others can use up is none. */
static void test_off_is_always_taken_in_place_of_the_next_change(void)
{
    const uint64_t n = RECON_CHANGES + 1U;

    used_up();
    change(n, n - 1U, 0, off, sizeof(off));
    TEST_ASSERT_EQUAL_size_t(1, app[0].len);
    (void)drain();
    unsigned int writes = pal.store.writes;
    change(n + 1U, n, 0, off, sizeof(off));        /* off already: nothing to hurry for */
    TEST_ASSERT_EQUAL_UINT(0, changes(n + 1U, n + 1U));
    pal.now_ms += CHANGE_MS;
    TEST_ASSERT_EQUAL_UINT(0, changes(n + 1U, n + 1U));
    TEST_ASSERT_EQUAL_UINT(writes, pal.store.writes);
    pal.now_ms += CHANGE_MS;
    TEST_ASSERT_EQUAL_UINT(1, changes(n + 1U, n + 1U));
}

static void test_what_isnt_stored_uses_up_no_change(void)
{
    (void)online();
    (void)drain();
    TEST_ASSERT_EQUAL_UINT(1, changes(1, 1));
    for (unsigned int i = 0; i < 30U; i++) {
        change(1, 0, 0, level5, sizeof(level5));   /* the same once more */
        change(2, 0, 0, level3, sizeof(level3));   /* for another state */
        app[0].refuse = true;
        change(2, 1, 0, level3, sizeof(level3));
        app[0].refuse = false;
        (void)drain();
    }
    TEST_ASSERT_EQUAL_UINT(RECON_CHANGES - 1U, changes(2, RECON_CHANGES + 1U));
}

/* Each try may wear a flash that fails. */
static void test_a_change_that_storage_refuses_uses_one_up(void)
{
    (void)online();
    (void)drain();
    TEST_ASSERT_EQUAL_UINT(RECON_CHANGES - 1U, changes(1, RECON_CHANGES - 1U));
    pal.n_log = 0;
    pal.store.write_fails = IOTC_E_INTERNAL;
    TEST_ASSERT_EQUAL_UINT(0, changes(RECON_CHANGES, RECON_CHANGES));
    pal.store.write_fails = IOTC_OK;
    TEST_ASSERT_EQUAL_UINT(0, changes(RECON_CHANGES, RECON_CHANGES));
    TEST_ASSERT_EQUAL_UINT(1, said_too_often("display"));
}

/* Off once more than the others, but not without end: storage that refuses
 * it leaves the domain on, and the cloud sends it again and again. */
static void test_off_isnt_written_without_end_where_storage_refuses_it(void)
{
    used_up();
    unsigned int writes = pal.store.writes;

    pal.store.write_fails = IOTC_E_INTERNAL;
    for (unsigned int i = 0; i < 50U; i++) {
        change(RECON_CHANGES + 1U, RECON_CHANGES, 0, off, sizeof(off));
        (void)drain();
    }
    TEST_ASSERT_EQUAL_UINT(writes + 1U, pal.store.writes);
    pal.store.write_fails = IOTC_OK;
    pal.now_ms += CHANGE_MS;
    change(RECON_CHANGES + 1U, RECON_CHANGES, 0, off, sizeof(off));
    TEST_ASSERT_EQUAL_size_t(1, app[0].len);
}

/* In a flood, one line a minute; and what the health report tells ends once
 * no change has been dropped for as long as the next one takes. */
static void test_a_flood_is_said_once_a_minute_and_is_a_problem_until_it_is_quiet(void)
{
    const uint64_t n = RECON_CHANGES + 1U;

    used_up();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_log_level(&client, 0, IOTC_LOG_WARN));   /* the log is short */
    TEST_ASSERT_FALSE(iotc_module_config_waits(&client));
    for (unsigned int s = 0; s < 119U; s++) {
        TEST_ASSERT_EQUAL_UINT(0, changes(n, n));
        TEST_ASSERT_TRUE(iotc_module_config_waits(&client));
        TEST_ASSERT_EQUAL_UINT(1U + s / 60U, said_too_often("display"));
        pal.now_ms += 1000U;
    }
    pal.now_ms += CHANGE_MS - 1001U;               /* the last was a second ago */
    uint32_t next = settle();
    TEST_ASSERT_TRUE(iotc_module_config_waits(&client));
    TEST_ASSERT_EQUAL_UINT32(1, next - pal.now_ms);    /* it wakes for the end */
    pal.now_ms += 1U;
    (void)settle();
    TEST_ASSERT_FALSE(iotc_module_config_waits(&client));
}

static void test_the_health_report_tells_that_changes_wait(void)
{
    with_health = true;
    used_up();
    (void)changes(RECON_CHANGES + 1U, RECON_CHANGES + 1U);
    TEST_ASSERT_EQUAL_STRING("config_waits", health.problems[0].code);
    TEST_ASSERT_TRUE(health.problems[0].active);
    pal.now_ms += CHANGE_MS;
    (void)settle();
    TEST_ASSERT_FALSE(health.problems[0].active);
}

static void test_the_time_without_a_connection_counts(void)
{
    used_up();
    lose();
    pal.now_ms += CHANGE_MS;                       /* main() has the clock wrap in it too */
    reconnect(false);
    suback();
    (void)drain();
    TEST_ASSERT_EQUAL_UINT(1, changes(RECON_CHANGES + 1U, RECON_CHANGES + 2U));
}

/* A request for the content of display, as it is now. */
static void fetch_display(void)
{
    uint8_t buf[64];
    recon_writer_t w;
    const recon_head_t *h = &recon.dev.domains[0].head;

    for (int i = 0; strcmp(h->name, "display") != 0; i++) {
        h = &recon.dev.domains[i].head;
    }
    recon_w_init(&w, buf, sizeof(buf));
    recon_w_head(&w, 5, 3);
    recon_w_text(&w, "v");
    recon_w_uint(&w, 1);
    recon_w_text(&w, "hash");
    recon_w_bytes(&w, RECON_CBOR_BSTR, h->hash, RECON_HASH_BYTES);
    recon_w_text(&w, "domain");
    recon_w_text(&w, "display");
    from_cloud(IN("fetch"), &w);
}

/* Each answer costs data: 20 at once, the full report one of them, and then
 * one each 30 s, with what is there then. */
static void test_requests_without_end_get_20_answers_and_then_one_each_30_s(void)
{
    unsigned int n = 1;                            /* the full report */

    TEST_ASSERT_EQUAL_UINT(20, RECON_ANSWERS);
    TEST_ASSERT_EQUAL_UINT32(30000, ANSWER_MS);
    ack(IN("state/ack"), online());
    (void)drain();
    for (unsigned int i = 0; i < 100U; i++) {
        fetch_display();
        n += drain();
    }
    TEST_ASSERT_EQUAL_UINT(RECON_ANSWERS, n);

    uint32_t numbers = recon.dev.in_block;
    TEST_ASSERT_EQUAL_UINT(1, changes(1, 1));      /* taken at once, though its answer waits */
    TEST_ASSERT_EQUAL_UINT32(numbers, recon.dev.in_block);   /* no report made for nothing */
    recon.resend_ms += 3600000U;                   /* another reason to wake, every few seconds */
    TEST_ASSERT_EQUAL_UINT32(recon.answer_ms + ANSWER_MS, step());   /* and it wakes for the answer */

    pal.now_ms = recon.answer_ms + ANSWER_MS;
    (void)settle();
    recon_span_t report = sent_cbor(OUT("state"));      /* a report before a content */
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(report, "display"), "n"));
    TEST_ASSERT_TRUE(nothing_more_sent());
    ack(IN("state/ack"), get_uint(report, "seq"));
    fetch_display();
    pal.now_ms += ANSWER_MS;
    (void)settle();
    recon_span_t content = sent_cbor(OUT("content"));
    recon_span_t bytes;
    TEST_ASSERT_TRUE(recon_cbor_bytes(get(content, "content"), RECON_CBOR_BSTR, &bytes));
    TEST_ASSERT_EQUAL_MEMORY(level5, bytes.p, sizeof(level5));   /* what is there now */
    TEST_ASSERT_TRUE(nothing_more_sent());
}

/* As for changes: exactly 20, as there is one count for all domains. */
static void test_a_burst_gets_20_answers_whenever_it_comes(void)
{
    ack(IN("state/ack"), online());
    (void)drain();
    for (uint32_t i = 0; i < ANSWER_MS / 1000U; i++) {
        pal.now_ms += (RECON_ANSWERS * ANSWER_MS) + (i * 1000U);
        (void)settle();
        unsigned int n = drain();                  /* what was owed since the last burst */
        for (unsigned int k = 0; k < 40U; k++) {
            fetch_display();
            n += drain();
            pal.now_ms += 100U;
        }
        TEST_ASSERT_EQUAL_UINT(RECON_ANSWERS, n);
        pal.now_ms += ANSWER_MS - 4000U - 1U;
        (void)settle();
        TEST_ASSERT_TRUE(nothing_more_sent());
        pal.now_ms += 1U;
        (void)settle();
        TEST_ASSERT_EQUAL_UINT(1, drain());
    }
}

/* --- The client's own domains: debug and mqtt (recon_own.c) ------------------------------------ */

/* Their contents, deterministic CBOR, as the JSON beside each. */
static const uint8_t debug_set[] = {   /* {"level": {"reg": "debug", "default": "warn"}} */
    0xa1, 0x65, 'l', 'e', 'v', 'e', 'l', 0xa2, 0x63, 'r', 'e', 'g', 0x65, 'd', 'e', 'b', 'u', 'g',
    0x67, 'd', 'e', 'f', 'a', 'u', 'l', 't', 0x64, 'w', 'a', 'r', 'n',
};
static const uint8_t mqtt_set[] = {   /* {"backoff": {"base_ms": 2000}, "keep_alive_s": 300} */
    0xa2, 0x67, 'b', 'a', 'c', 'k', 'o', 'f', 'f', 0xa1, 0x67, 'b', 'a', 's', 'e', '_', 'm', 's', 0x19, 0x07, 0xd0,
    0x6c, 'k', 'e', 'e', 'p', '_', 'a', 'l', 'i', 'v', 'e', '_', 's', 0x19, 0x01, 0x2c,
};
static const uint8_t mqtt_refused_max[] = {   /* {"backoff": {"refused_max_ms": 7200000}} */
    0xa1, 0x67, 'b', 'a', 'c', 'k', 'o', 'f', 'f', 0xa1, 0x6e, 'r', 'e', 'f', 'u', 's', 'e', 'd', '_', 'm', 'a',
    'x', '_', 'm', 's', 0x1a, 0x00, 0x6d, 0xdd, 0x00,
};
static const uint8_t empty_map[] = { 0xa0 };

typedef struct {
    const char *what;
    uint8_t content[48];
    size_t len;
} bad_t;
#define BAD(what, ...) { what, { __VA_ARGS__ }, sizeof((const uint8_t[]){ __VA_ARGS__ }) }

static recon_result_t licensed_edit(const char *domain, const uint8_t *content, size_t len)
{
    return iotc_recon_local_edit(&recon, domain, content, len, (const uint8_t *)"ok", 2, 1800000000U, -1);
}

static void test_the_client_s_debug_domain_sets_log_levels_now(void)
{
    (void)online();
    TEST_ASSERT_EQUAL_INT(RECON_OK, licensed_edit("debug", debug_set, sizeof(debug_set)));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_WARN, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_CORE));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_DEBUG, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_REG));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_WARN, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_RECON));

    /* The whole of the levels: the empty map is the build's. */
    TEST_ASSERT_EQUAL_INT(RECON_OK, licensed_edit("debug", empty_map, sizeof(empty_map)));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_LEVEL, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_CORE));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_LEVEL, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_REG));
}

static void test_a_debug_content_with_any_part_wrong_is_refused_whole(void)
{
    static const bad_t bad[] = {
        BAD("unknown log module", 0xa1, 0x65, 'l', 'e', 'v', 'e', 'l', 0xa1, 0x63, 't', 'l', 's', 0x65, 'd', 'e',
            'b', 'u', 'g'),
        BAD("not a log level", 0xa1, 0x65, 'l', 'e', 'v', 'e', 'l', 0xa1, 0x64, 'c', 'o', 'r', 'e', 0x64, 'l', 'o',
            'u', 'd'),
        BAD("a number", 0xa1, 0x65, 'l', 'e', 'v', 'e', 'l', 0xa1, 0x64, 'c', 'o', 'r', 'e', 0x03),
        BAD("unknown setting", 0xa1, 0x65, 't', 'r', 'a', 'c', 'e', 0xf5),
        BAD("not a map", 0x80),
    };

    (void)online();
    for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(RECON_E_INVALID, licensed_edit("debug", bad[k].content, bad[k].len), bad[k].what);
        TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_LOG_LEVEL, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_CORE),
                                      bad[k].what);
    }
}

static void test_the_client_s_mqtt_domain_sets_the_next_connection_s_settings(void)
{
    iotc_mqtt_settings_t builtin;
    iotc_mqtt_settings_t s;

    (void)online();
    iotc_module_mqtt_settings(&client, &builtin);
    TEST_ASSERT_EQUAL_INT(RECON_OK, licensed_edit("mqtt", mqtt_set, sizeof(mqtt_set)));
    iotc_module_mqtt_settings(&client, &s);
    TEST_ASSERT_EQUAL_UINT16(300, s.keep_alive_s);
    TEST_ASSERT_EQUAL_UINT32(2000, s.backoff.base_ms);
    TEST_ASSERT_EQUAL_UINT32(builtin.backoff.max_ms, s.backoff.max_ms);   /* left out: the built-in */
    TEST_ASSERT_EQUAL_UINT32(builtin.backoff.refused_ms, s.backoff.refused_ms);
    TEST_ASSERT_EQUAL_UINT32(builtin.backoff.refused_max_ms, s.backoff.refused_max_ms);

    /* The refused delay's largest limit (CONN-10). */
    TEST_ASSERT_EQUAL_INT(RECON_OK, licensed_edit("mqtt", mqtt_refused_max, sizeof(mqtt_refused_max)));
    iotc_module_mqtt_settings(&client, &s);
    TEST_ASSERT_EQUAL_UINT32(7200000, s.backoff.refused_max_ms);

    /* The whole of the settings: the empty map is the built-in ones. */
    TEST_ASSERT_EQUAL_INT(RECON_OK, licensed_edit("mqtt", empty_map, sizeof(empty_map)));
    iotc_module_mqtt_settings(&client, &s);
    TEST_ASSERT_EQUAL_UINT16(builtin.keep_alive_s, s.keep_alive_s);
    TEST_ASSERT_EQUAL_UINT32(builtin.backoff.base_ms, s.backoff.base_ms);
}

static void test_an_mqtt_content_with_any_part_wrong_is_refused_whole(void)
{
    static const bad_t bad[] = {
        BAD("keep-alive under 30", 0xa1, 0x6c, 'k', 'e', 'e', 'p', '_', 'a', 'l', 'i', 'v', 'e', '_', 's', 0x18,
            0x1d),
        BAD("keep-alive over 1200", 0xa1, 0x6c, 'k', 'e', 'e', 'p', '_', 'a', 'l', 'i', 'v', 'e', '_', 's', 0x19,
            0x04, 0xb1),
        BAD("keep-alive as text", 0xa1, 0x6c, 'k', 'e', 'e', 'p', '_', 'a', 'l', 'i', 'v', 'e', '_', 's', 0x63, '3',
            '0', '0'),
        BAD("base over max", 0xa1, 0x67, 'b', 'a', 'c', 'k', 'o', 'f', 'f', 0xa2, 0x66, 'm', 'a', 'x', '_', 'm', 's',
            0x19, 0x03, 0xe8, 0x67, 'b', 'a', 's', 'e', '_', 'm', 's', 0x19, 0xea, 0x60),
        BAD("refused under a minute", 0xa1, 0x67, 'b', 'a', 'c', 'k', 'o', 'f', 'f', 0xa1, 0x6a, 'r', 'e', 'f', 'u',
            's', 'e', 'd', '_', 'm', 's', 0x19, 0xea, 0x5f),
        BAD("refused over refused_max", 0xa1, 0x67, 'b', 'a', 'c', 'k', 'o', 'f', 'f', 0xa2, 0x6a, 'r', 'e', 'f',
            'u', 's', 'e', 'd', '_', 'm', 's', 0x1a, 0x00, 0x6d, 0xdd, 0x00, 0x6e, 'r', 'e', 'f', 'u', 's', 'e', 'd',
            '_', 'm', 'a', 'x', '_', 'm', 's', 0x1a, 0x00, 0x36, 0xee, 0x80),
        BAD("refused_max over a day", 0xa1, 0x67, 'b', 'a', 'c', 'k', 'o', 'f', 'f', 0xa1, 0x6e, 'r', 'e', 'f', 'u',
            's', 'e', 'd', '_', 'm', 'a', 'x', '_', 'm', 's', 0x1a, 0x05, 0x26, 0x5c, 0x01),
        BAD("unknown setting", 0xa1, 0x64, 'w', 'i', 'l', 'l', 0xf5),
        BAD("unknown backoff setting", 0xa1, 0x67, 'b', 'a', 'c', 'k', 'o', 'f', 'f', 0xa1, 0x66, 'j', 'i', 't', 't',
            'e', 'r', 0x01),
    };
    iotc_mqtt_settings_t builtin;
    iotc_mqtt_settings_t s;

    (void)online();
    iotc_module_mqtt_settings(&client, &builtin);
    for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(RECON_E_INVALID, licensed_edit("mqtt", bad[k].content, bad[k].len), bad[k].what);
        iotc_module_mqtt_settings(&client, &s);
        TEST_ASSERT_EQUAL_UINT16_MESSAGE(builtin.keep_alive_s, s.keep_alive_s, bad[k].what);
        TEST_ASSERT_EQUAL_MEMORY_MESSAGE(&builtin.backoff, &s.backoff, sizeof(s.backoff), bad[k].what);
    }
}

static void restart(void);

/* --- The health report's domain (HLT-5) -------------------------------------- */

static const uint8_t health_900[] = { 0xa1, 0x6a, 'i', 'n', 't', 'e', 'r', 'v', 'a', 'l', '_', 's', 0x19, 0x03, 0x84 };

static void test_the_health_domain_sets_the_reports_interval(void)
{
    with_health = true;
    (void)online();
    TEST_ASSERT_EQUAL_UINT32(7200, health.interval_s);   /* the empty map: the application's */
    change_of("health", 1, 0, 0, health_900, sizeof(health_900));
    TEST_ASSERT_EQUAL_UINT32(900, health.interval_s);
    with_health = true;
    restart();
    (void)online();
    TEST_ASSERT_EQUAL_UINT32(900, health.interval_s);    /* kept */
    change_of("health", 2, 1, 0, empty_map, sizeof(empty_map));
    TEST_ASSERT_EQUAL_UINT32(7200, health.interval_s);
}

static void test_a_health_content_with_any_part_wrong_is_refused(void)
{
    static const bad_t bad[] = {
        BAD("299 s", 0xa1, 0x6a, 'i', 'n', 't', 'e', 'r', 'v', 'a', 'l', '_', 's', 0x19, 0x01, 0x2b),
        BAD("over a day", 0xa1, 0x6a, 'i', 'n', 't', 'e', 'r', 'v', 'a', 'l', '_', 's', 0x1a, 0x00, 0x01, 0x51, 0x81),
        BAD("text", 0xa1, 0x6a, 'i', 'n', 't', 'e', 'r', 'v', 'a', 'l', '_', 's', 0x63, '9', '0', '0'),
        BAD("unknown setting", 0xa1, 0x61, 'x', 0x19, 0x03, 0x84),
        BAD("and one more", 0xa2, 0x61, 'x', 0x01, 0x6a, 'i', 'n', 't', 'e', 'r', 'v', 'a', 'l', '_', 's', 0x19, 0x03,
            0x84),
        BAD("not a map", 0x01),
    };

    with_health = true;
    (void)online();
    for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(RECON_E_INVALID, licensed_edit("health", bad[k].content, bad[k].len), bad[k].what);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(7200, health.interval_s, bad[k].what);
    }
}

/* --- Local edits (2.8) ------------------------------------------------------------------------- */

static void test_a_local_edit_with_a_licence_is_applied_reported_and_audited(void)
{
    (void)online();
    TEST_ASSERT_EQUAL_INT(RECON_E_SIGNATURE, iotc_recon_local_edit(&recon, "display", level5, sizeof(level5),
                                                                   (const uint8_t *)"no", 2, 1800000000U, -1));
    TEST_ASSERT_EQUAL_INT(RECON_OK, iotc_recon_local_edit(&recon, "display", level5, sizeof(level5),
                                                          (const uint8_t *)"ok", 2, 1800000000U, 3));
    TEST_ASSERT_EQUAL_UINT(2, app[0].applied);
    int edit = fake_pal_find_log(&pal, "recon.edit");
    TEST_ASSERT_EQUAL_STRING("signature", fake_pal_log_str(&pal, edit, "recon_result"));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_WARN, pal.log[edit].e.level);
    TEST_ASSERT_EQUAL_STRING("ok", fake_pal_log_str(&pal, last_log("recon.edit"), "recon_result"));
    (void)settle();
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(sent_cbor(OUT("state")), "display"), "e"));
    recon_span_t audit = sent_cbor(OUT("audit"));
    recon_span_t event;
    uint64_t count = 0;
    TEST_ASSERT_TRUE(recon_cbor_array(get(audit, "events"), &count, &event));
    TEST_ASSERT_EQUAL_UINT64(1, count);
    TEST_ASSERT_EQUAL_UINT64(3, get_uint(event, "reason"));
    TEST_ASSERT_EQUAL_UINT64(1800000000U, get_uint(event, "at"));
    ack(IN("audit/ack"), get_uint(event, "seq"));
    pal.now_ms += RESEND_MS;
    (void)settle();
    (void)sent_cbor(OUT("state"));   /* the report isn't acknowledged: again */
    TEST_ASSERT_TRUE(nothing_more_sent());   /* but the audit is */
}

static void test_without_a_verifier_every_local_edit_is_refused(void)
{
    defaults();
    rcfg.verify = NULL;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    attach();
    TEST_ASSERT_EQUAL_INT(RECON_E_NOT_ALLOWED, iotc_recon_local_edit(&recon, "display", level5, sizeof(level5),
                                                                     (const uint8_t *)"ok", 2, 1800000000U, -1));
}

/* --- Restarts and firmware updates -------------------------------------------------------- */

/* The device restarts: RAM gone, storage kept. */
static void restart(void)
{
    static fake_store_t store;

    store = pal.store;
    tearDown();
    setUp();
    pal.store = store;
    memset(app, 0, sizeof(app));
}

static void test_after_a_restart_it_applies_what_storage_kept_and_numbers_reports_higher(void)
{
    uint64_t seq = online();

    change(1, 0, 0, level5, sizeof(level5));
    restart();
    uint64_t later = online();
    TEST_ASSERT_EQUAL_MEMORY(level5, app[0].content, sizeof(level5));   /* not the initial content */
    TEST_ASSERT_TRUE(later > seq + 1U);   /* a new block */
}

static void test_a_restart_keeps_the_life_and_lost_counters_start_a_new_one(void)
{
    static const uint8_t cut_short[] = { 1, 0, 0 };
    recon_span_t report = online_report();
    uint64_t life = life_of(report);

    change(1, 0, 0, level5, sizeof(level5));
    restart();
    report = online_report();
    TEST_ASSERT_EQUAL_UINT64(life, life_of(report));
    uint64_t seq = get_uint(report, "seq");

    /* The counters lost, the domains kept: a new life, its numbers from
     * the start again, and the domains as storage has them. */
    restart();
    fake_pal_put_record(&pal, "recon_c", cut_short, sizeof(cut_short));
    pal.next_random = 0x40;   /* not the bytes the first life took */
    report = online_report();
    TEST_ASSERT_NOT_EQUAL_UINT64(life, life_of(report));
    TEST_ASSERT_TRUE(get_uint(report, "seq") < seq);
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(report, "display"), "n"));
    TEST_ASSERT_EQUAL_MEMORY(level5, app[0].content, sizeof(level5));
}

static void test_a_domain_record_damaged_in_storage_starts_again_from_its_initial_content(void)
{
    static uint8_t record[sizeof(recon_head_t) + RECON_DOMAIN_BYTES];
    size_t len = 0;

    (void)online();
    change(1, 0, 0, level5, sizeof(level5));
    restart();
    /* One bit of display's content: {"level": 5} would read as {"level": 7}. */
    TEST_ASSERT_NOT_NULL(fake_pal_record(&pal, "recon_d2", &len));
    TEST_ASSERT_EQUAL_size_t(sizeof(recon_head_t) + sizeof(level5), len);
    memcpy(record, fake_pal_record(&pal, "recon_d2", &len), len);
    record[len - 1U] ^= 0x02;
    fake_pal_put_record(&pal, "recon_d2", record, len);
    recon_span_t report = online_report();
    TEST_ASSERT_EQUAL_MEMORY(level3, app[0].content, sizeof(level3));   /* the initial content, not level 7 */
    TEST_ASSERT_EQUAL_UINT64(0, get_uint(entry(report, "display"), "n"));   /* the cloud sends it again */
    int started = last_log("recon.started");
    TEST_ASSERT_EQUAL_UINT32(1, log_u32(started, "damaged"));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_WARN, pal.log[started].e.level);
}

static void test_after_a_restart_the_client_s_domains_apply_what_storage_kept(void)
{
    iotc_mqtt_settings_t s;

    (void)online();
    TEST_ASSERT_EQUAL_INT(RECON_OK, licensed_edit("debug", debug_set, sizeof(debug_set)));
    TEST_ASSERT_EQUAL_INT(RECON_OK, licensed_edit("mqtt", mqtt_set, sizeof(mqtt_set)));
    restart();
    (void)online();
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_DEBUG, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_REG));
    iotc_module_mqtt_settings(&client, &s);
    TEST_ASSERT_EQUAL_UINT16(300, s.keep_alive_s);
}

static void test_a_firmware_with_a_later_schema_converts_the_content(void)
{
    (void)online();
    restart();
    display_schema = 2;   /* the new firmware's */
    recon_span_t display = entry(online_report(), "display");
    display_schema = 1;
    TEST_ASSERT_EQUAL_MEMORY(level3, app[0].content, sizeof(level3));   /* converted as it was */
    TEST_ASSERT_EQUAL_UINT64(2, get_uint(display, "schema"));
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(get(display, "from"), "schema"));
}

/* --- Storage that refuses the start's writes ------------------------------------------------ */

static void time_passes(uint32_t ms)
{
    pal.now_ms += ms;
    (void)settle();
}

/* Connected and subscribed, while storage refuses writes: no report. */
static void online_but_unkept(void)
{
    defaults();
    after_init = attach;
    connected();
    suback();
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_SUBSCRIBING, iotc_recon_state(&recon));
}

static void test_a_full_storage_keeps_the_module_silent_until_it_takes_the_start(void)
{
    uint64_t seq = online();
    uint64_t life = recon.dev.counts.life;

    change(1, 0, 0, level5, sizeof(level5));
    restart();
    pal.store.write_fails = IOTC_E_FULL;
    online_but_unkept();
    TEST_ASSERT_EQUAL_MEMORY(level5, app[0].content, sizeof(level5));   /* as storage has it */
    TEST_ASSERT_EQUAL_UINT(1, app[0].applied);

    /* Nothing that couldn't be kept: a change, an edit. */
    change(2, 1, 0, level3, sizeof(level3));
    TEST_ASSERT_EQUAL_STRING("not_online", fake_pal_log_str(&pal, last_log("recon.ignored"), "recon_why"));
    TEST_ASSERT_EQUAL_INT(RECON_E_STORAGE, licensed_edit("display", level3, sizeof(level3)));
    TEST_ASSERT_EQUAL_UINT(1, app[0].applied);

    /* Room again, just before the next try, and at it. */
    pal.store.write_fails = IOTC_OK;
    time_passes(IOTC_RECON_STORAGE_MIN_MS - 1000U);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_INT(RECON_E_STORAGE, licensed_edit("display", level3, sizeof(level3)));   /* not yet */
    TEST_ASSERT_EQUAL_UINT(1, app[0].applied);
    time_passes(1000);
    recon_span_t report = sent_cbor(OUT("state"));   /* on the same connection */
    TEST_ASSERT_EQUAL_HEX8(0xf5, get(report, "full").p[0]);
    TEST_ASSERT_EQUAL_UINT64(life, get_uint(report, "life"));   /* the stored one: the cloud knows it */
    TEST_ASSERT_TRUE(get_uint(report, "seq") > seq + 1U);
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(report, "display"), "n"));
    TEST_ASSERT_EQUAL_MEMORY(level5, app[0].content, sizeof(level5));
    TEST_ASSERT_TRUE(last_log("recon.started") >= 0);
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_ONLINE, iotc_recon_state(&recon));
    change(2, 1, 0, level3, sizeof(level3));
    TEST_ASSERT_EQUAL_MEMORY(level3, app[0].content, sizeof(level3));
}

static void test_a_new_device_with_a_full_storage_adds_its_domains_once_there_is_room(void)
{
    pal.store.write_fails = IOTC_E_FULL;
    online_but_unkept();
    TEST_ASSERT_EQUAL_MEMORY(level3, app[0].content, sizeof(level3));
    pal.store.write_fails = IOTC_OK;
    time_passes(IOTC_RECON_STORAGE_MIN_MS);
    recon_span_t report = sent_cbor(OUT("state"));
    TEST_ASSERT_EQUAL_UINT64(0, get_uint(entry(report, "display"), "n"));
    TEST_ASSERT_EQUAL_UINT64(0, get_uint(entry(report, "mqtt"), "n"));
}

/* Not read either at the start, as a flash that didn't answer: what it
 * has is applied once it does. */
static void test_storage_back_with_its_contents_applies_them(void)
{
    (void)online();
    change(1, 0, 0, level5, sizeof(level5));
    restart();
    pal.store.none = true;
    online_but_unkept();
    TEST_ASSERT_EQUAL_MEMORY(level3, app[0].content, sizeof(level3));   /* the initial content, for now */
    pal.store.none = false;
    time_passes(IOTC_RECON_STORAGE_MIN_MS);
    TEST_ASSERT_EQUAL_MEMORY(level5, app[0].content, sizeof(level5));
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(sent_cbor(OUT("state")), "display"), "n"));
}

static void test_storage_back_while_offline_is_reported_at_the_next_connection(void)
{
    pal.store.write_fails = IOTC_E_FULL;
    online_but_unkept();
    lose();
    pal.store.write_fails = IOTC_OK;
    pal.resolve_result = IOTC_PAL_WOULD_BLOCK;   /* no network for the while */
    pal.now_ms += IOTC_RECON_STORAGE_MIN_MS;
    (void)step();
    TEST_ASSERT_TRUE(last_log("recon.started") >= 0);
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_OFFLINE, iotc_recon_state(&recon));
}

/* Any one of a start's writes refused: the start isn't kept, and the next
 * try is as good as a first. */
static void test_each_write_of_a_start_can_fail(void)
{
    for (unsigned int k = 1; k <= 5U; k++) {   /* the counters, then four domains */
        restart();
        memset(&pal.store, 0, sizeof(pal.store));
        pal.store.fail_at = k;
        online_but_unkept();
        time_passes(IOTC_RECON_STORAGE_MIN_MS);
        recon_span_t report = sent_cbor(OUT("state"));
        TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(report, "display"), "schema"));
        TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(report, "telemetry"), "schema"));
        TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(report, "debug"), "schema"));
        TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(report, "mqtt"), "schema"));
    }
}

/* A failing flash isn't worn out by the tries. */
static void test_the_tries_grow_apart_to_an_hour(void)
{
    uint32_t wait = IOTC_RECON_STORAGE_MIN_MS;

    defaults();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    pal.store.write_fails = IOTC_E_INTERNAL;
    attach();
    for (int i = 0; i < 9; i++) {
        unsigned int before = pal.store.writes;

        pal.now_ms += wait - 1U;
        (void)step();
        TEST_ASSERT_EQUAL_UINT(before, pal.store.writes);
        pal.now_ms += 1U;
        (void)step();
        TEST_ASSERT_TRUE(pal.store.writes > before);
        wait = wait < IOTC_RECON_STORAGE_MAX_MS / 2U ? wait * 2U : IOTC_RECON_STORAGE_MAX_MS;
    }
    TEST_ASSERT_EQUAL_UINT32(IOTC_RECON_STORAGE_MAX_MS, wait);
    TEST_ASSERT_EQUAL_UINT(1, app[0].applied);   /* the application isn't told again for nothing */
}

/* A content of an older schema can be converted only at a start: a try
 * later leaves it as it is, and never puts the empty map in its place. */
static void test_a_content_not_converted_for_want_of_storage_is_kept_for_the_next_start(void)
{
    (void)online();
    change(1, 0, 0, level5, sizeof(level5));
    restart();
    pal.store.write_fails = IOTC_E_FULL;
    display_schema = 2;   /* a new firmware's first start */
    online_but_unkept();
    TEST_ASSERT_EQUAL_MEMORY(level5, app[0].content, sizeof(level5));   /* converted, for the application */
    pal.store.write_fails = IOTC_OK;
    time_passes(IOTC_RECON_STORAGE_MIN_MS);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_MEMORY(level5, app[0].content, sizeof(level5));

    restart();
    recon_span_t display = entry(online_report(), "display");
    display_schema = 1;
    TEST_ASSERT_EQUAL_UINT64(2, get_uint(display, "schema"));
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(display, "n"));
    TEST_ASSERT_EQUAL_MEMORY(level5, app[0].content, sizeof(level5));
}

/* --- With the registration (2.11) --------------------------------------------------------- */

static void attach_both(void)
{
    static iotc_reg_config_t gcfg;

    attach();   /* the model first: registration writes its announcement at start */
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.model = iotc_recon_model(&recon);
    memset(&reg, 0, sizeof(reg));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_reg_init(&reg, &client, &gcfg));
}

static void test_it_reports_once_registered_and_the_registration_announces_its_limits(void)
{
    char reply[128];
    iotc_json_t j;
    iotc_json_t config;
    const char *model;
    size_t len;
    uint32_t n = 0;

    defaults();
    after_init = attach_both;
    connected();
    /* The module's subscription, the registration's: no config/{domain}. */
    fake_broker_suback(&pal, sent_sub(0x80, FILTER), 0, NULL);
    fake_broker_suback(&pal, sent_sub(0x80, "c2d/" SERIAL "/register/ack"), 0, NULL);
    (void)settle();
    fake_publish_t p = sent_publish();
    TEST_ASSERT_EQUAL_STRING("d2c/" SERIAL "/register", p.topic);
    TEST_ASSERT_TRUE(nothing_more_sent());   /* no report before the registration is stored */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_parse(&j, (const char *)p.payload, p.payload_len));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_obj(&j, "config", &config));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_str(&config, "model", &model, &len));
    TEST_ASSERT_EQUAL_INT(0, strncmp(model, "recon", len));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_u32(&config, "domain_bytes", &n));
    TEST_ASSERT_EQUAL_UINT32(RECON_DOMAIN_BYTES, n);

    const char *req;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_str(&j, "req", &req, &len));
    (void)snprintf(reply, sizeof(reply), "{\"v\":1,\"req\":\"%.*s\",\"result\":\"stored\"}", (int)len, req);
    fake_broker_publish(&pal, "c2d/" SERIAL "/register/ack", reply, strlen(reply), 0, 0);
    (void)settle();
    (void)sent_cbor(OUT("state"));   /* registered: the full report */
}

/* The registration, answered with result: the request ID from the
 * registration p. */
static void answer(fake_publish_t p, const char *result)
{
    char reply[160];
    iotc_json_t j;
    const char *req;
    size_t len;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_parse(&j, (const char *)p.payload, p.payload_len));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_str(&j, "req", &req, &len));
    (void)snprintf(reply, sizeof(reply), "{\"v\":1,\"req\":\"%.*s\",\"result\":\"%s\",\"reason\":\"r\"}", (int)len,
                   req, result);
    fake_broker_publish(&pal, "c2d/" SERIAL "/register/ack", reply, strlen(reply), 0, 0);
    (void)settle();
}

/* Connected with registration, both subscribed: the registration sent. */
static fake_publish_t registering(void)
{
    defaults();
    after_init = attach_both;
    connected();
    fake_broker_suback(&pal, sent_sub(0x80, FILTER), 0, NULL);
    fake_broker_suback(&pal, sent_sub(0x80, "c2d/" SERIAL "/register/ack"), 0, NULL);
    (void)settle();
    fake_publish_t p = sent_publish();
    TEST_ASSERT_EQUAL_STRING("d2c/" SERIAL "/register", p.topic);
    return p;
}

/* The announcement's state, into out. */
static void announced_state(char *out, size_t cap)
{
    char json[256];
    iotc_json_writer_t w;
    iotc_json_t j;
    const char *s;
    size_t len;

    iotc_json_begin(&w, json, sizeof(json));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_recon_announce(&w, &recon));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_finish(&w, &len));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_parse(&j, json, len));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_str(&j, "state", &s, &len));
    TEST_ASSERT_TRUE(len < cap);
    memcpy(out, s, len);
    out[len] = '\0';
}

/* The cloud guide's worked example (section 3): the client's two domains,
 * debug and mqtt, at schema 1 and empty. */
static void test_the_state_digest_is_the_contracts_example(void)
{
    char state[40];
    char json[256];
    iotc_json_writer_t w;
    size_t len;

    defaults();
    rcfg.n_domains = 0;   /* the client's own only */
    after_init = attach;
    connected();
    announced_state(state, sizeof(state));
    TEST_ASSERT_EQUAL_STRING("a1a061e3e9e25c1f9ffc19c037de3299", state);

    iotc_json_begin(&w, json, sizeof(json));   /* without the module: the limits alone */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_recon_announce(&w, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_finish(&w, &len));
    TEST_ASSERT_NULL(strstr(json, "state"));
}

static void test_the_state_digest_follows_the_content(void)
{
    char before[40];
    char after[40];

    (void)online();
    announced_state(before, sizeof(before));
    TEST_ASSERT_EQUAL_INT(RECON_OK, licensed_edit("debug", debug_set, sizeof(debug_set)));
    announced_state(after, sizeof(after));
    TEST_ASSERT_TRUE(strcmp(before, after) != 0);
}

/* REG-13: held, the gate shut, configuration goes on. */
static void test_held_it_reports_in_full_and_takes_changes(void)
{
    answer(registering(), "hold");
    TEST_ASSERT_EQUAL_INT(IOTC_REG_HELD, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_ONLINE, iotc_recon_state(&recon));
    recon_span_t report = sent_cbor(OUT("state"));
    recon_span_t full = get(report, "full");
    TEST_ASSERT_EQUAL_UINT8(0xf5, full.p[0]);
    TEST_ASSERT_EQUAL_INT(IOTC_E_GATED, iotc_publish(&client, &msg, NULL));

    ack(IN("state/ack"), get_uint(report, "seq"));
    change(1, 0, 0, level5, sizeof(level5));   /* the cloud puts it right */
    TEST_ASSERT_EQUAL_MEMORY(level5, app[0].content, sizeof(level5));
    TEST_ASSERT_EQUAL_UINT64(1, get_uint(entry(sent_cbor(OUT("state")), "display"), "n"));
}

static void test_refused_it_doesnt_report(void)
{
    answer(registering(), "refused");
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REFUSED, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_INT(IOTC_RECON_SUBSCRIBING, iotc_recon_state(&recon));
    TEST_ASSERT_TRUE(nothing_more_sent());
}

/* --- The mqtt domain falls back (RCN-22) -------------------------------------------------- */

/* The next registration this connection sends, its subscriptions answered
 * on the way. */
static fake_publish_t next_registration(void)
{
    fake_packet_t k;
    fake_publish_t p;
    uint16_t id = 0;
    char f[128];
    uint8_t options;

    for (;;) {
        (void)settle();
        TEST_ASSERT_TRUE_MESSAGE(fake_broker_next(&pal, &sent_pos, &k), "no registration");
        if (fake_broker_parse_sub(&k, &id, f, sizeof(f), &options) && k.type == 0x80) {
            fake_broker_suback(&pal, id, 0, NULL);
        } else if (fake_broker_parse_publish(&k, &p) && strcmp(p.topic, "d2c/" SERIAL "/register") == 0) {
            return p;
        }
    }
}

/* The mqtt domain's header, as the device has it. */
static const recon_head_t *mqtt_head(void)
{
    for (int i = 0; i < recon.dev.count; i++) {
        if (strcmp(recon.dev.domains[i].head.name, "mqtt") == 0) {
            return &recon.dev.domains[i].head;
        }
    }
    TEST_FAIL_MESSAGE("no mqtt domain");
    return NULL;
}

/* Registered, online, and mqtt's content changed by the cloud: on trial. */
static void mqtt_on_trial(void)
{
    answer(registering(), "stored");
    ack(IN("state/ack"), get_uint(sent_cbor(OUT("state")), "seq"));
    change_of("mqtt", 1, 0, 0, mqtt_set, sizeof(mqtt_set));
    iotc_mqtt_settings_t s;
    iotc_module_mqtt_settings(&client, &s);
    TEST_ASSERT_EQUAL_UINT16(300, s.keep_alive_s);
    TEST_ASSERT_TRUE(mqtt_head()->on_trial);
}

/* What this connection sent, read past: the next packet is the next's. */
static void read_past(void)
{
    fake_packet_t k;

    while (fake_broker_next(&pal, &sent_pos, &k)) {
    }
}

/* Lost, and connected again. The log kept is the last connection's: the
 * fake PAL's has room for a few. */
static void again(void)
{
    read_past();
    pal.n_log = 0;
    lose();
    reconnect(false);
}

#define MINUTES(n) ((uint32_t)(n) * 60000U)

/* So many attempts whose CONNECT isn't accepted, each gap_ms after the
 * last's backoff: the connection closed before the CONNACK, or, if
 * refuse, the CONNACK refused. From the backoff, to the backoff. */
static void not_accepted(unsigned int n, uint32_t gap_ms, bool refuse)
{
    fake_packet_t k;

    for (unsigned int i = 0; i < n; i++) {
        read_past();
        pal.n_log = 0;
        pal.rx_closed = false;
        pal.now_ms += gap_ms;
        if ((int32_t)(client.deadline_ms - pal.now_ms) > 0) {
            pal.now_ms = client.deadline_ms;
        }
        (void)settle();
        TEST_ASSERT_EQUAL_INT(IOTC_MQTT_CONNECTING, iotc_state(&client));
        TEST_ASSERT_TRUE(fake_broker_next(&pal, &sent_pos, &k));
        TEST_ASSERT_EQUAL_HEX8(0x10, k.type);   /* CONNECT */
        if (refuse) {
            fake_broker_connack(&pal, false, FAKE_RC_SERVER_UNAVAILABLE, 0);
        } else {
            pal.rx_closed = true;
        }
        (void)settle();
        TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    }
}

/* The connection accepted, and lost before the registration is answered. */
static void accepted_unanswered(uint32_t gap_ms)
{
    read_past();
    pal.now_ms += gap_ms;
    reconnect(false);
    (void)next_registration();
    read_past();
    lose();
}

static void test_mqtt_content_not_accepted_three_times_over_half_an_hour_goes_back_to_what_it_had(void)
{
    iotc_mqtt_settings_t builtin;
    iotc_mqtt_settings_t s;

    mqtt_on_trial();
    builtin = recon.builtin;
    read_past();
    lose();   /* registration answered on it: not counted */
    not_accepted(1, 0, false);
    accepted_unanswered(MINUTES(10));   /* not counted, nor a pass */
    not_accepted(1, MINUTES(10), false);
    not_accepted(1, MINUTES(5), false);   /* the third, 25 minutes after the first */
    TEST_ASSERT_TRUE(mqtt_head()->on_trial);
    TEST_ASSERT_EQUAL_INT(-1, last_log("recon.fallback"));
    not_accepted(1, MINUTES(5), true);   /* past the span: a refusal counts too */
    TEST_ASSERT_FALSE(mqtt_head()->on_trial);

    int i = last_log("recon.fallback");
    TEST_ASSERT_TRUE(i >= 0);
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_ERROR, log_level(i));
    TEST_ASSERT_EQUAL_STRING("mqtt", fake_pal_log_str(&pal, i, "domain"));
    TEST_ASSERT_EQUAL_UINT32(RECON_FALLBACK_BEFORE, log_u32(i, "fallback"));
    TEST_ASSERT_EQUAL_UINT32(1, log_u32(i, "rejected"));
    TEST_ASSERT_EQUAL_UINT32(IOTC_MQTT_FALLBACK_TRIES, log_u32(i, "failures"));
    TEST_ASSERT_EQUAL_UINT32(IOTC_REASON_CONNACK_REFUSED, log_u32(i, "reason"));
    TEST_ASSERT_TRUE(log_u32(i, "ms") >= IOTC_MQTT_FALLBACK_SPAN_MS);
    iotc_module_mqtt_settings(&client, &s);
    TEST_ASSERT_EQUAL_UINT16(builtin.keep_alive_s, s.keep_alive_s);   /* the next attempt's */
    TEST_ASSERT_EQUAL_UINT32(0, mqtt_head()->n);
    TEST_ASSERT_EQUAL_UINT32(1, mqtt_head()->back);

    /* The content before is the device's own: never taken back. */
    not_accepted(IOTC_MQTT_FALLBACK_TRIES, MINUTES(20), false);
    TEST_ASSERT_EQUAL_INT(-1, last_log("recon.fallback"));
    TEST_ASSERT_EQUAL_UINT32(0, mqtt_head()->n);
}

/* #8: a server in an attacker's hands for a few minutes can't take a
 * change back, however many connections it ends. */
static void test_quick_endings_take_a_change_back_only_once_they_span_half_an_hour(void)
{
    uint32_t from;

    mqtt_on_trial();
    read_past();
    lose();
    from = pal.now_ms;
    not_accepted(5, 0, false);   /* at the backoff's pace */
    TEST_ASSERT_TRUE(mqtt_head()->on_trial);
    TEST_ASSERT_EQUAL_UINT32(1, mqtt_head()->n);
    TEST_ASSERT_TRUE(pal.now_ms - from < IOTC_MQTT_FALLBACK_SPAN_MS);

    not_accepted(1, IOTC_MQTT_FALLBACK_SPAN_MS, false);   /* still failing half an hour on: a bad change */
    TEST_ASSERT_FALSE(mqtt_head()->on_trial);
    TEST_ASSERT_EQUAL_UINT32(0, mqtt_head()->n);
}

/* A span the integrator gives, as the system tests do: the change goes
 * back once the attempts span it. */
static void test_a_given_span_is_the_one_waited_for(void)
{
    uint32_t from;

    span_ms = MINUTES(1);
    mqtt_on_trial();
    TEST_ASSERT_EQUAL_UINT32(MINUTES(1), recon.cfg.fallback_span_ms);
    read_past();
    lose();
    from = pal.now_ms;
    not_accepted(IOTC_MQTT_FALLBACK_TRIES, 0, false);
    while (mqtt_head()->on_trial) {
        TEST_ASSERT_TRUE(pal.now_ms - from < MINUTES(1) + MINUTES(5));   /* a backoff past the span, at most */
        not_accepted(1, 0, false);
    }
    TEST_ASSERT_TRUE(pal.now_ms - from >= MINUTES(1));
    TEST_ASSERT_EQUAL_UINT32(0, mqtt_head()->n);
}

/* #8: a connection accepted carried the domain's keep-alive: its end is the
 * network's or the server's, never counted. */
static void test_connections_accepted_and_lost_never_take_a_change_back(void)
{
    mqtt_on_trial();
    read_past();
    lose();
    for (int i = 0; i < 5; i++) {
        accepted_unanswered(MINUTES(15));
    }
    TEST_ASSERT_TRUE(mqtt_head()->on_trial);
    TEST_ASSERT_EQUAL_UINT32(1, mqtt_head()->n);
    TEST_ASSERT_EQUAL_INT(-1, last_log("recon.fallback"));
}

static void test_an_answer_passes_the_trial_and_starts_the_count_again(void)
{
    mqtt_on_trial();
    read_past();
    lose();
    not_accepted(IOTC_MQTT_FALLBACK_TRIES - 1U, MINUTES(20), false);
    reconnect(false);
    answer(next_registration(), "hold");   /* held is answered too */
    TEST_ASSERT_FALSE(mqtt_head()->on_trial);
    read_past();
    lose();
    not_accepted(IOTC_MQTT_FALLBACK_TRIES - 1U, MINUTES(20), false);   /* counted from 0 again */
    TEST_ASSERT_EQUAL_UINT32(1, mqtt_head()->n);
    TEST_ASSERT_EQUAL_INT(-1, last_log("recon.fallback"));

    /* Content that passed, and fails now: the initial content, at n 0. */
    not_accepted(1, MINUTES(20), false);
    int i = last_log("recon.fallback");
    TEST_ASSERT_TRUE(i >= 0);
    TEST_ASSERT_EQUAL_UINT32(RECON_FALLBACK_INITIAL, log_u32(i, "fallback"));
    TEST_ASSERT_EQUAL_UINT32(1, log_u32(i, "rejected"));
    TEST_ASSERT_EQUAL_UINT32(0, mqtt_head()->n);
}

static void test_without_registration_a_connection_passes_the_trial(void)
{
    uint64_t seq = online();

    ack(IN("state/ack"), seq);
    change_of("mqtt", 1, 0, 0, mqtt_set, sizeof(mqtt_set));
    TEST_ASSERT_TRUE(mqtt_head()->on_trial);
    again();
    TEST_ASSERT_FALSE(mqtt_head()->on_trial);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_new_device_starts_each_domain_from_its_initial_content_and_applies_it);
    RUN_TEST(test_a_configuration_that_cant_work_is_refused);
    RUN_TEST(test_without_storage_it_starts_from_the_initial_contents_and_says_so);
    RUN_TEST(test_topics_or_messages_over_the_profile_s_limits_fail_at_start);
    RUN_TEST(test_a_start_takes_the_default_resend_time_and_a_life_without_a_random_source);
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_subscription_over_the_servers_limit_is_said_once);
    RUN_TEST(test_a_server_without_wildcards_gets_no_configuration_said_once);
#endif
    RUN_TEST(test_a_subscription_the_server_doesnt_allow_is_said_once);
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_report_larger_than_the_server_takes_stays_owed_and_is_tried_at_its_resend_time);
#endif
    RUN_TEST(test_connected_and_subscribed_it_sends_its_full_report);
    RUN_TEST(test_a_report_is_resent_until_acknowledged);
    RUN_TEST(test_a_lost_connection_takes_it_offline_and_the_next_one_reports_in_full);
    RUN_TEST(test_a_refused_subscription_is_asked_for_again_after_the_resend_time);
    RUN_TEST(test_a_report_with_no_room_to_go_is_sent_once_there_is);
    RUN_TEST(test_a_change_is_applied_and_answered_in_the_step_that_read_it);
    RUN_TEST(test_a_change_for_another_state_is_answered_with_the_state_and_not_applied);
    RUN_TEST(test_a_content_the_application_refuses_is_rejected);
    RUN_TEST(test_a_fetch_is_answered_with_the_content);
    RUN_TEST(test_messages_of_unknown_types_and_before_the_full_report_are_ignored);
    RUN_TEST(test_20_changes_at_once_are_taken_and_then_one_each_10_minutes);
    RUN_TEST(test_a_burst_gets_20_changes_whenever_it_comes);
    RUN_TEST(test_a_burst_gets_one_more_at_most_while_another_domain_waits);
    RUN_TEST(test_no_more_than_20_are_saved_up);
    RUN_TEST(test_a_very_long_time_saves_up_no_more_and_no_less);
    RUN_TEST(test_off_is_always_taken_in_place_of_the_next_change);
    RUN_TEST(test_what_isnt_stored_uses_up_no_change);
    RUN_TEST(test_a_change_that_storage_refuses_uses_one_up);
    RUN_TEST(test_off_isnt_written_without_end_where_storage_refuses_it);
    RUN_TEST(test_a_flood_is_said_once_a_minute_and_is_a_problem_until_it_is_quiet);
    RUN_TEST(test_the_health_report_tells_that_changes_wait);
    RUN_TEST(test_the_time_without_a_connection_counts);
    start_ms = 0U - CHANGE_MS / 2U;                /* the clock wraps while it waits */
    RUN_TEST(test_the_time_without_a_connection_counts);
    start_ms = 0U - CHANGE_MS / 2U;
    RUN_TEST(test_20_changes_at_once_are_taken_and_then_one_each_10_minutes);
    RUN_TEST(test_requests_without_end_get_20_answers_and_then_one_each_30_s);
    RUN_TEST(test_a_burst_gets_20_answers_whenever_it_comes);
    RUN_TEST(test_the_client_s_debug_domain_sets_log_levels_now);
    RUN_TEST(test_a_debug_content_with_any_part_wrong_is_refused_whole);
    RUN_TEST(test_the_client_s_mqtt_domain_sets_the_next_connection_s_settings);
    RUN_TEST(test_an_mqtt_content_with_any_part_wrong_is_refused_whole);
    RUN_TEST(test_the_health_domain_sets_the_reports_interval);
    RUN_TEST(test_a_health_content_with_any_part_wrong_is_refused);
    RUN_TEST(test_a_domain_record_damaged_in_storage_starts_again_from_its_initial_content);
    RUN_TEST(test_after_a_restart_the_client_s_domains_apply_what_storage_kept);
    RUN_TEST(test_a_local_edit_with_a_licence_is_applied_reported_and_audited);
    RUN_TEST(test_without_a_verifier_every_local_edit_is_refused);
    RUN_TEST(test_after_a_restart_it_applies_what_storage_kept_and_numbers_reports_higher);
    RUN_TEST(test_a_restart_keeps_the_life_and_lost_counters_start_a_new_one);
    RUN_TEST(test_reports_carry_the_life_and_an_acknowledgement_of_another_clears_nothing);
    RUN_TEST(test_a_content_rejected_before_the_application_sees_it_is_logged_with_why);
    RUN_TEST(test_a_firmware_with_a_later_schema_converts_the_content);
    RUN_TEST(test_a_full_storage_keeps_the_module_silent_until_it_takes_the_start);
    RUN_TEST(test_a_new_device_with_a_full_storage_adds_its_domains_once_there_is_room);
    RUN_TEST(test_storage_back_with_its_contents_applies_them);
    RUN_TEST(test_storage_back_while_offline_is_reported_at_the_next_connection);
    RUN_TEST(test_each_write_of_a_start_can_fail);
    RUN_TEST(test_the_tries_grow_apart_to_an_hour);
    RUN_TEST(test_a_content_not_converted_for_want_of_storage_is_kept_for_the_next_start);
    RUN_TEST(test_it_reports_once_registered_and_the_registration_announces_its_limits);
    RUN_TEST(test_the_state_digest_is_the_contracts_example);
    RUN_TEST(test_the_state_digest_follows_the_content);
    RUN_TEST(test_held_it_reports_in_full_and_takes_changes);
    RUN_TEST(test_refused_it_doesnt_report);
    RUN_TEST(test_mqtt_content_not_accepted_three_times_over_half_an_hour_goes_back_to_what_it_had);
    RUN_TEST(test_quick_endings_take_a_change_back_only_once_they_span_half_an_hour);
    RUN_TEST(test_connections_accepted_and_lost_never_take_a_change_back);
    RUN_TEST(test_a_given_span_is_the_one_waited_for);
    RUN_TEST(test_an_answer_passes_the_trial_and_starts_the_count_again);
    RUN_TEST(test_without_registration_a_connection_passes_the_trial);
    return UNITY_END();
}
