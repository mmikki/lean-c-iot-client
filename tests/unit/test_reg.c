/* The registration module (REG-3 to REG-11; api-design.md, sections 5 and
 * 15, 6b), on the real core over the fake PAL and the fake broker
 * (decision 2). */
#include <stdio.h>
#include <string.h>

#include "api_vectors.h"
#include "fixture.h"
#include "iotc/iotc_reg.h"
#include "transport.h"

#define SERIAL "SX100-000300"
#define TOPIC_ACK "c2d/" SERIAL "/register/ack"
#define TOPIC_CONFIG "c2d/" SERIAL "/config/+"
#define TOPIC_REGISTER "d2c/" SERIAL "/register"
#define REFUSED_MS 60000U

static iotc_reg_t reg;
static iotc_reg_config_t rcfg;
static iotc_reg_event_t reg_events[16];
static unsigned int n_reg_events;
static char refused_reason[IOTC_REG_REASON_MAX + 1];
static char req[9];             /* the last registration's request ID */
static unsigned int section_calls;
static iotc_status_t section_status;

static iotc_status_t write_app(iotc_json_writer_t *w, void *ctx)
{
    (void)ctx;
    section_calls++;
    iotc_json_str(w, "version", "0.4.1");
    return section_status;
}

static iotc_status_t write_big(iotc_json_writer_t *w, void *ctx)
{
    static char big[IOTC_REG_PAYLOAD_MAX];
    (void)ctx;
    memset(big, 'x', sizeof(big) - 1U);
    iotc_json_str(w, "blob", big);
    return IOTC_OK;
}

static iotc_status_t check_ok(void *ctx, const iotc_json_t *settings, iotc_cfg_when_t *when, const char **reason)
{
    (void)ctx;
    (void)settings;
    (void)reason;
    *when = IOTC_CFG_NOW;
    return IOTC_OK;
}

static void apply_nothing(void *ctx, const iotc_json_t *settings)
{
    (void)ctx;
    (void)settings;
}

static iotc_reg_section_t sections[2] = {
    { "app", write_app, NULL },
    { "big", write_big, NULL },
};
static iotc_cfg_domain_t domains[IOTC_REG_DOMAINS_MAX + 1] = {
    { "telemetry", check_ok, apply_nothing, NULL },
};

static void on_reg_event(void *ctx, const iotc_reg_event_t *e)
{
    (void)ctx;
    if (n_reg_events < sizeof(reg_events) / sizeof(reg_events[0])) {
        reg_events[n_reg_events++] = *e;
    }
    if (e->type == IOTC_REG_EV_REFUSED) {
        snprintf(refused_reason, sizeof(refused_reason), "%s", e->reason);
    }
}

/* The example's platform section (register.schema.json). */
static iotc_status_t example_platform(iotc_json_writer_t *w)
{
    iotc_json_str(w, "model", "sensor-x");
    iotc_json_str(w, "fw", "1.2.0");
    iotc_json_obj(w, "boot");
    iotc_json_u32(w, "count", 17);
    iotc_json_str(w, "reason", "watchdog");
    iotc_json_end(w);
    return IOTC_OK;
}

/* The module's configuration: the application's section, and one domain. */
static void reg_defaults(void)
{
    memset(&reg, 0, sizeof(reg));
    memset(&rcfg, 0, sizeof(rcfg));
    rcfg.sections = sections;
    rcfg.n_sections = 1;
    rcfg.domains = domains;
    rcfg.n_domains = 1;
    rcfg.ack_timeout_ms = 2000;
    rcfg.on_event = on_reg_event;
    n_reg_events = 0;
    refused_reason[0] = '\0';
    section_calls = 0;
    section_status = IOTC_OK;
    iotc_transport_plain_tls_version = 0x0304U;
    cfg.backoff.refused_ms = REFUSED_MS;
    cfg.keep_alive_s = 3600;   /* no PINGREQ within any test's time */
}

static void attach_reg(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_reg_init(&reg, &client, &rcfg));
}

static void connected_with_reg(void)
{
    reg_defaults();
    after_init = attach_reg;
    connected();
}

static unsigned int count_reg(iotc_reg_event_type_t type)
{
    unsigned int n = 0;
    for (unsigned int i = 0; i < n_reg_events; i++) {
        n += reg_events[i].type == type ? 1U : 0U;
    }
    return n;
}

/* The module's two SUBSCRIBEs, in order, answered with SUBACKs. */
static void subacks_with(uint8_t ack_code, uint8_t config_code)
{
    uint16_t ack_id = sent_sub(0x80, TOPIC_ACK);
    uint16_t config_id = sent_sub(0x80, TOPIC_CONFIG);

    fake_broker_suback(&pal, ack_id, ack_code, NULL);
    fake_broker_suback(&pal, config_id, config_code, NULL);
    (void)settle();
}

static void subacks(void)
{
    subacks_with(0, 0);
}

/* The registration that went next: QoS 0 to d2c/{serial}/register. Its
 * request ID goes to req. */
static fake_publish_t registration(void)
{
    fake_publish_t p = sent_publish();
    iotc_json_t j;
    const char *s;
    size_t n;

    TEST_ASSERT_EQUAL_STRING(TOPIC_REGISTER, p.topic);
    TEST_ASSERT_EQUAL_UINT8(0, p.qos);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_parse(&j, (const char *)p.payload, p.payload_len));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_str(&j, "req", &s, &n));
    TEST_ASSERT_EQUAL_size_t(8, n);
    memcpy(req, s, 8);
    req[8] = '\0';
    for (size_t i = 0; i < 8U; i++) {
        TEST_ASSERT_TRUE((req[i] >= '0' && req[i] <= '9') || (req[i] >= 'a' && req[i] <= 'f'));
    }
    return p;
}

/* The cloud's acknowledgement. */
static void ack_json(const char *json)
{
    fake_broker_publish(&pal, TOPIC_ACK, json, strlen(json), 0, 0);
    (void)settle();
}

static void ack(const char *id, const char *result, const char *reason)
{
    char json[256];

    if (reason != NULL) {
        snprintf(json, sizeof(json), "{\"v\":1,\"req\":\"%s\",\"result\":\"%s\",\"reason\":\"%s\"}", id, result,
                 reason);
    } else {
        snprintf(json, sizeof(json), "{\"v\":1,\"req\":\"%s\",\"result\":\"%s\",\"time\":\"2026-12-08T10:00:00Z\"}",
                 id, result);
    }
    ack_json(json);
}

static void registered(void)
{
    connected_with_reg();
    subacks();
    (void)registration();
    ack(req, "stored", NULL);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERED, iotc_reg_state(&reg));
}

/* The last log event with this name, or -1. */
static int last_log(const char *event)
{
    int found = -1;
    int i = -1;
    while ((i = fake_pal_find_log_from(&pal, event, i + 1)) >= 0) {
        found = i;
    }
    return found;
}

/* Step at each deadline until t, without anything arriving. */
static void run_until(uint32_t t)
{
    for (int i = 0; i < 100 && (int32_t)(t - pal.now_ms) > 0; i++) {
        uint32_t next = settle();
        pal.now_ms = (int32_t)(next - t) < 0 ? next : t;
    }
    (void)settle();
}

/* --- Starting (REG-3) ------------------------------------------------------------ */

static void test_init_checks_its_arguments_and_needs_the_client_started(void)
{
    reg_defaults();
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_reg_init(&reg, &client, &rcfg));   /* before iotc_init() */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_reg_init(NULL, &client, &rcfg));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_reg_init(&reg, NULL, &rcfg));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_reg_init(&reg, &client, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_reg_init(&reg, &client, &rcfg));
    TEST_ASSERT_EQUAL_INT(IOTC_REG_OFFLINE, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(1, section_calls);   /* the registration, written once to check it fits */
}

static void test_init_refuses_names_and_handlers_the_contract_wont_take(void)
{
    static const char *const bad_sections[] = { "client", "config", "App", "9app", "a-b", "" };
    iotc_reg_section_t twice[2] = { { "app", write_app, NULL }, { "app", write_app, NULL } };
    iotc_cfg_domain_t bad_domains[] = {
        { "mqtt", check_ok, apply_nothing, NULL },          /* the client's */
        { "Telemetry", check_ok, apply_nothing, NULL },
        { "telemetry", NULL, apply_nothing, NULL },
        { "telemetry", check_ok, NULL, NULL },
    };
    iotc_reg_section_t s = { NULL, write_app, NULL };
    iotc_reg_section_t no_write = { "app", NULL, NULL };
    iotc_cfg_domain_t d;
    int i;

    reg_defaults();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    rcfg.sections = &s;
    for (size_t k = 0; k < sizeof(bad_sections) / sizeof(bad_sections[0]); k++) {
        s.name = bad_sections[k];
        TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_E_ARG, iotc_reg_init(&reg, &client, &rcfg), bad_sections[k]);
    }
    rcfg.sections = &no_write;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_reg_init(&reg, &client, &rcfg));
    rcfg.sections = twice;
    rcfg.n_sections = 2;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_reg_init(&reg, &client, &rcfg));
    i = last_log("reg.failed");
    TEST_ASSERT_EQUAL_STRING("config", fake_pal_log_str(&pal, i, "why"));
    TEST_ASSERT_EQUAL_STRING("app", fake_pal_log_str(&pal, i, "section"));

    rcfg.sections = sections;
    rcfg.n_sections = 1;
    rcfg.domains = &d;
    for (size_t k = 0; k < sizeof(bad_domains) / sizeof(bad_domains[0]); k++) {
        d = bad_domains[k];
        TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_reg_init(&reg, &client, &rcfg));
    }
    for (size_t k = 0; k <= IOTC_REG_DOMAINS_MAX; k++) {
        static char names[IOTC_REG_DOMAINS_MAX + 1][8];
        snprintf(names[k], sizeof(names[k]), "d%u", (unsigned int)k);
        domains[k] = (iotc_cfg_domain_t){ names[k], check_ok, apply_nothing, NULL };
    }
    rcfg.domains = domains;
    rcfg.n_domains = IOTC_REG_DOMAINS_MAX + 1U;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_reg_init(&reg, &client, &rcfg));
    rcfg.n_domains = IOTC_REG_DOMAINS_MAX;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_reg_init(&reg, &client, &rcfg));
    domains[0] = (iotc_cfg_domain_t){ "telemetry", check_ok, apply_nothing, NULL };
}

static void test_a_registration_that_cant_fit_fails_at_start_naming_its_section(void)
{
    int i;

    reg_defaults();
    rcfg.n_sections = 2;   /* app, then big */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_reg_init(&reg, &client, &rcfg));
    i = last_log("reg.failed");
    TEST_ASSERT_TRUE(i >= 0);
    TEST_ASSERT_EQUAL_STRING("too_large", fake_pal_log_str(&pal, i, "why"));
    TEST_ASSERT_EQUAL_STRING("big", fake_pal_log_str(&pal, i, "section"));

    rcfg.n_sections = 1;
    section_status = IOTC_E_INTERNAL;   /* the section's own failure */
    TEST_ASSERT_EQUAL_INT(IOTC_E_INTERNAL, iotc_reg_init(&reg, &client, &rcfg));
    i = last_log("reg.failed");
    TEST_ASSERT_EQUAL_STRING("section", fake_pal_log_str(&pal, i, "why"));
    TEST_ASSERT_EQUAL_STRING("app", fake_pal_log_str(&pal, i, "section"));
}

static void test_topics_over_the_profiles_limits_fail_at_start(void)
{
    /* Topics of at most 24 bytes: the module's are longer. */
    static const iotc_profile_t tight = { 24, 7, 128, 0, UINT16_MAX, 4096, NULL };
    int i;

    reg_defaults();
    cfg.profile = &tight;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_reg_init(&reg, &client, &rcfg));
    i = last_log("reg.failed");
    TEST_ASSERT_EQUAL_STRING("topic", fake_pal_log_str(&pal, i, "section"));
}

/* --- Subscribing and registering (REG-4, REG-5, REG-9, REG-10) ------------------- */

static void test_it_subscribes_and_registers_only_after_both_subacks(void)
{
    uint16_t ack_id;
    uint16_t config_id;

    connected_with_reg();
    TEST_ASSERT_EQUAL_INT(IOTC_REG_SUBSCRIBING, iotc_reg_state(&reg));
    ack_id = sent_sub(0x80, TOPIC_ACK);
    config_id = sent_sub(0x80, TOPIC_CONFIG);
    TEST_ASSERT_TRUE(nothing_more_sent());

    fake_broker_suback(&pal, ack_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());   /* one SUBACK isn't enough */
    TEST_ASSERT_EQUAL_INT(IOTC_REG_SUBSCRIBING, iotc_reg_state(&reg));

    fake_broker_suback(&pal, config_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERING, iotc_reg_state(&reg));
    (void)registration();
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_TRUE(fake_pal_find_log(&pal, "reg.sent") >= 0);
}

static void test_the_registration_is_the_contracts_example_byte_for_byte(void)
{
    static const uint8_t id[4] = { 0x9c, 0x1f, 0x2a, 0x07 };
    fake_publish_t p;

    TEST_ASSERT_EQUAL_UINT(1, VECTORS_REGISTRATION_N);
    connected_with_reg();
    pal.device_info = example_platform;
    memcpy(pal.random, id, sizeof(id));
    pal.random_len = (uint8_t)sizeof(id);
    pal.random_pos = 0;
    subacks();
    p = registration();
#if IOTC_MQTT_V311
    TEST_ASSERT_NOT_NULL(strstr((const char *)p.payload, "\"mqtt\":\"3.1.1\""));
#else
    TEST_ASSERT_EQUAL_size_t(strlen(vectors_registration[0].json), p.payload_len);
    TEST_ASSERT_EQUAL_MEMORY(vectors_registration[0].json, p.payload, p.payload_len);
#endif
}

static void test_a_platform_that_knows_nothing_leaves_its_section_out(void)
{
    fake_publish_t p;

    connected_with_reg();
    subacks();
    p = registration();
    TEST_ASSERT_NULL(strstr((const char *)p.payload, "platform"));
}

static void test_it_resends_with_the_same_request_id_and_backoff(void)
{
    char first[9];
    uint32_t sent_at;
    uint32_t limit = 2000U;

    connected_with_reg();
    subacks();
    (void)registration();
    memcpy(first, req, sizeof(first));
    sent_at = pal.now_ms;
    for (unsigned int n = 0; n < 9U; n++) {
        uint32_t next = settle();
        uint32_t wait;

        /* At each deadline, the module's or the loop's own, until it sends. */
        do {
            TEST_ASSERT_TRUE_MESSAGE(next - sent_at <= limit, "no resend within the limit");
            pal.now_ms = next;
            next = settle();
        } while (nothing_more_sent());
        wait = pal.now_ms - sent_at;
        TEST_ASSERT_TRUE_MESSAGE(wait >= limit / 2U, "a resend before half the limit");
        (void)registration();
        TEST_ASSERT_EQUAL_STRING(first, req);
        sent_at = pal.now_ms;
        limit = limit * 2U > IOTC_REG_RESEND_MAX_MS ? IOTC_REG_RESEND_MAX_MS : limit * 2U;
    }
    TEST_ASSERT_EQUAL_UINT32(IOTC_REG_RESEND_MAX_MS, limit);   /* it reached its longest */
}

static void test_each_connection_has_a_new_request_id(void)
{
    char first[9];

    registered();
    memcpy(first, req, sizeof(first));
    lose();
    reconnect(false);
    subacks();
    (void)registration();
    TEST_ASSERT_TRUE(strcmp(first, req) != 0);
}

/* --- The acknowledgement and the gate (REG-6, REG-7, REG-8) --------------------- */

static void test_the_gate_is_closed_until_the_registration_is_stored(void)
{
    connected_with_reg();
    TEST_ASSERT_EQUAL_INT(IOTC_E_GATED, iotc_publish(&client, &msg, NULL));
    subacks();
    (void)registration();
    TEST_ASSERT_EQUAL_INT(IOTC_E_GATED, iotc_publish(&client, &msg, NULL));

    ack(req, "stored", NULL);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERED, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(1, count_reg(IOTC_REG_EV_REGISTERED));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    TEST_ASSERT_TRUE(fake_pal_find_log(&pal, "reg.ack") >= 0);

    /* No more resends. */
    pal.now_ms += IOTC_REG_RESEND_MAX_MS;
    (void)settle();
    (void)sent_publish();   /* the application's */
    TEST_ASSERT_TRUE(nothing_more_sent());
}

static void test_every_new_connection_starts_unregistered(void)
{
    registered();
    lose();
    TEST_ASSERT_EQUAL_INT(IOTC_REG_OFFLINE, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(1, count_reg(IOTC_REG_EV_UNREGISTERED));

    reconnect(false);
    TEST_ASSERT_EQUAL_INT(IOTC_E_GATED, iotc_publish(&client, &msg, NULL));
    subacks();   /* the core subscribes again after the lost session (MQTT-6) */
    (void)registration();
    ack(req, "stored", NULL);
    TEST_ASSERT_EQUAL_UINT(2, count_reg(IOTC_REG_EV_REGISTERED));
}

static void test_with_the_session_kept_it_registers_at_once(void)
{
    cfg.clean_session = false;
    registered();
    lose();
    reconnect(true);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERING, iotc_reg_state(&reg));
    (void)registration();   /* no SUBSCRIBE before it: the server kept them */
}

static void test_it_waits_for_subscriptions_made_again_after_a_lost_session(void)
{
    uint16_t ack_id;
    uint16_t config_id;

    registered();
    lose();
    reconnect(false);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_SUBSCRIBING, iotc_reg_state(&reg));
    ack_id = sent_sub(0x80, TOPIC_ACK);
    config_id = sent_sub(0x80, TOPIC_CONFIG);
    fake_broker_suback(&pal, ack_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());
    fake_broker_suback(&pal, config_id, 0, NULL);
    (void)settle();
    (void)registration();
}

static void test_acknowledgements_of_another_request_or_again_change_nothing(void)
{
    char other[9];

    connected_with_reg();
    subacks();
    (void)registration();
    memcpy(other, req, sizeof(other));
    other[0] = other[0] == '0' ? '1' : '0';

    ack(other, "stored", NULL);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERING, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_STRING("other_request", fake_pal_log_str(&pal, last_log("reg.ignored"), "why"));

    ack(req, "stored", NULL);
    ack(req, "refused", "too late");
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERED, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(1, count_reg(IOTC_REG_EV_REGISTERED));
    TEST_ASSERT_EQUAL_UINT(0, count_reg(IOTC_REG_EV_REFUSED));
    TEST_ASSERT_EQUAL_STRING("repeated", fake_pal_log_str(&pal, last_log("reg.ignored"), "why"));
}

static void test_acknowledgements_not_as_the_contract_has_them_are_ignored(void)
{
    static const char *const bad[] = {
        "not json",
        "{\"req\":\"%s\",\"result\":\"stored\"}",                   /* no v */
        "{\"v\":2,\"req\":\"%s\",\"result\":\"stored\"}",           /* another format */
        "{\"v\":1,\"result\":\"stored\"}",                          /* no req */
        "{\"v\":1,\"req\":\"%s\",\"result\":\"kept\"}",
        "{\"v\":1,\"req\":\"%s\",\"result\":\"refused\"}",          /* no reason */
    };

    connected_with_reg();
    subacks();
    (void)registration();
    for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
        char json[128];
        pal.n_log = 0;
        snprintf(json, sizeof(json), bad[k], req);
        ack_json(json);
        TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_REG_REGISTERING, iotc_reg_state(&reg), bad[k]);
        TEST_ASSERT_EQUAL_STRING_MESSAGE("invalid", fake_pal_log_str(&pal, last_log("reg.ignored"), "why"), bad[k]);
    }
}

static void test_refused_it_says_why_and_sends_nothing_more_on_the_connection(void)
{
    connected_with_reg();
    subacks();
    (void)registration();
    ack(req, "refused", "serial does not match the certificate");
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REFUSED, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(1, count_reg(IOTC_REG_EV_REFUSED));
    TEST_ASSERT_EQUAL_STRING("serial does not match the certificate", refused_reason);
    TEST_ASSERT_EQUAL_INT(IOTC_E_GATED, iotc_publish(&client, &msg, NULL));

    run_until(pal.now_ms + 2U * REFUSED_MS);   /* past the refused delay too */
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REFUSED, iotc_reg_state(&reg));
    TEST_ASSERT_TRUE(nothing_more_sent());
}

static void test_refused_it_registers_on_a_later_connection_only_after_the_delay(void)
{
    uint32_t refused_at;

    connected_with_reg();
    subacks();
    (void)registration();
    ack(req, "refused", "not yet");
    refused_at = pal.now_ms;
    lose();
    reconnect(false);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REFUSED, iotc_reg_state(&reg));
    subacks();   /* subscribed in the meantime */
    TEST_ASSERT_TRUE(nothing_more_sent());

    run_until(refused_at + REFUSED_MS - 1U);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REFUSED, iotc_reg_state(&reg));
    TEST_ASSERT_TRUE(nothing_more_sent());
    run_until(refused_at + REFUSED_MS);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERING, iotc_reg_state(&reg));
    (void)registration();
}

static void test_a_refused_subscription_is_a_refusal(void)
{
    connected_with_reg();
    subacks_with(0, FAKE_SUBACK_REFUSED(0x87));
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REFUSED, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(1, count_reg(IOTC_REG_EV_REFUSED));
    TEST_ASSERT_EQUAL_STRING("subscription refused", refused_reason);
    TEST_ASSERT_EQUAL_STRING("subscribe_refused", fake_pal_log_str(&pal, last_log("reg.failed"), "why"));
    TEST_ASSERT_TRUE(nothing_more_sent());
}

static void test_configuration_before_the_acknowledgement_is_dropped_and_logged(void)
{
    static const char domain[] = "{\"v\":1,\"version\":\"7\",\"settings\":{}}";

    connected_with_reg();
    subacks();
    (void)registration();
    fake_broker_publish(&pal, "c2d/" SERIAL "/config/debug", domain, sizeof(domain) - 1U, 0, 0);
    (void)settle();
    TEST_ASSERT_EQUAL_STRING("not_registered", fake_pal_log_str(&pal, last_log("reg.ignored"), "why"));
    TEST_ASSERT_TRUE(nothing_more_sent());
}

static void test_no_random_bytes_no_registration_until_there_are(void)
{
    connected_with_reg();
    pal.random_fails = true;
    subacks();
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_STRING("random", fake_pal_log_str(&pal, last_log("reg.failed"), "why"));
    pal.random_fails = false;
    pal.now_ms = settle();
    (void)settle();
    (void)registration();
}

static void test_the_state_is_logged(void)
{
    registered();
    TEST_ASSERT_EQUAL_STRING("registered", fake_pal_log_str(&pal, last_log("reg.state"), "reg_state"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_init_checks_its_arguments_and_needs_the_client_started);
    RUN_TEST(test_init_refuses_names_and_handlers_the_contract_wont_take);
    RUN_TEST(test_a_registration_that_cant_fit_fails_at_start_naming_its_section);
    RUN_TEST(test_topics_over_the_profiles_limits_fail_at_start);
    RUN_TEST(test_it_subscribes_and_registers_only_after_both_subacks);
    RUN_TEST(test_the_registration_is_the_contracts_example_byte_for_byte);
    RUN_TEST(test_a_platform_that_knows_nothing_leaves_its_section_out);
    RUN_TEST(test_it_resends_with_the_same_request_id_and_backoff);
    RUN_TEST(test_each_connection_has_a_new_request_id);
    RUN_TEST(test_the_gate_is_closed_until_the_registration_is_stored);
    RUN_TEST(test_every_new_connection_starts_unregistered);
    RUN_TEST(test_with_the_session_kept_it_registers_at_once);
    RUN_TEST(test_it_waits_for_subscriptions_made_again_after_a_lost_session);
    RUN_TEST(test_acknowledgements_of_another_request_or_again_change_nothing);
    RUN_TEST(test_acknowledgements_not_as_the_contract_has_them_are_ignored);
    RUN_TEST(test_refused_it_says_why_and_sends_nothing_more_on_the_connection);
    RUN_TEST(test_refused_it_registers_on_a_later_connection_only_after_the_delay);
    RUN_TEST(test_a_refused_subscription_is_a_refusal);
    RUN_TEST(test_configuration_before_the_acknowledgement_is_dropped_and_logged);
    RUN_TEST(test_no_random_bytes_no_registration_until_there_are);
    RUN_TEST(test_the_state_is_logged);
    return UNITY_END();
}
