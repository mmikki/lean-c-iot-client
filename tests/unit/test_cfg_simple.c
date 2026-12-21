/* The simple configuration model (CFG-1 to CFG-6, CFG-8, CFG-10;
 * api-design.md, sections 5, 15 and 25), as a module beside the
 * registration module, on the real core over the fake PAL and the fake
 * broker (decision 2). */
#include <stdio.h>
#include <string.h>

#include "api_vectors.h"
#include "iotc/iotc_cfg_simple.h"
#include "reg_fixture.h"

static iotc_cfg_simple_t simple;
static iotc_cfg_simple_config_t scfg;
static iotc_cfg_event_t cfg_events[16];
static unsigned int n_cfg_events;

/* The application's telemetry domain: refuses with refuse_with if set,
 * and counts what it applies. */
static const char *refuse_with;
static unsigned int applied;
static char applied_version[IOTC_CFG_SIMPLE_VERSION_MAX + 1];
static uint32_t interval_s;

static iotc_status_t check_ok(void *ctx, const iotc_json_t *settings, iotc_cfg_when_t *when, const char **reason)
{
    (void)ctx;
    (void)settings;
    *when = IOTC_CFG_NOW;
    if (refuse_with != NULL) {
        *reason = refuse_with;
        return IOTC_E_FORMAT;
    }
    return IOTC_OK;
}

static void apply_nothing(void *ctx, const iotc_json_t *settings, const char *version)
{
    (void)ctx;
    applied++;
    (void)snprintf(applied_version, sizeof(applied_version), "%s", version);
    (void)iotc_json_get_u32(settings, "interval_s", &interval_s);
}

static iotc_cfg_domain_t domains[IOTC_CFG_SIMPLE_DOMAINS_MAX + 1] = {
    { "telemetry", check_ok, apply_nothing, NULL, false },
};

static void on_cfg_event(void *ctx, const iotc_cfg_event_t *e)
{
    /* Valid only during the call: kept for the test. */
    static char domain[16][IOTC_CFG_SIMPLE_NAME_MAX + 1];
    static char version[16][IOTC_CFG_SIMPLE_VERSION_MAX + 1];
    static char reason[16][IOTC_REG_REASON_MAX + 1];
    unsigned int n = n_cfg_events;

    (void)ctx;
    if (n >= sizeof(cfg_events) / sizeof(cfg_events[0])) {
        return;
    }
    snprintf(domain[n], sizeof(domain[n]), "%s", e->domain);
    snprintf(version[n], sizeof(version[n]), "%s", e->version);
    snprintf(reason[n], sizeof(reason[n]), "%s", e->reason != NULL ? e->reason : "");
    cfg_events[n] = *e;
    cfg_events[n].domain = domain[n];
    cfg_events[n].version = version[n];
    cfg_events[n].reason = reason[n];
    n_cfg_events++;
}

static const iotc_cfg_event_t *last_config(void)
{
    TEST_ASSERT_TRUE_MESSAGE(n_cfg_events > 0U, "no configuration event");
    return &cfg_events[n_cfg_events - 1U];
}

/* The model's configuration: the application's telemetry domain. */
static void simple_defaults(void)
{
    memset(&simple, 0, sizeof(simple));
    memset(&scfg, 0, sizeof(scfg));
    scfg.domains = domains;
    scfg.n_domains = 1;
    scfg.on_event = on_cfg_event;
    n_cfg_events = 0;
    refuse_with = NULL;
    applied = 0;
    interval_s = 0;
}

/* The model starts before registration, as an application starts them. */
static void start_simple(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_cfg_simple_init(&simple, &client, &scfg));
    rcfg.model = iotc_cfg_simple_model(&simple);
}

/* --- Starting ---------------------------------------------------------------------- */

static void test_init_checks_its_arguments_and_needs_the_client_started(void)
{
    reg_defaults();
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_cfg_simple_init(&simple, &client, &scfg));   /* before iotc_init() */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_cfg_simple_init(NULL, &client, &scfg));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_cfg_simple_init(&simple, NULL, &scfg));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_cfg_simple_init(&simple, &client, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_cfg_simple_init(&simple, &client, &scfg));
}

static void test_a_model_started_after_the_client_s_first_step_is_refused(void)
{
    reg_defaults();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    (void)step();   /* modules attach before it */
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_cfg_simple_init(&simple, &client, &scfg));
}

static void test_init_refuses_domains_the_contract_wont_take(void)
{
    iotc_cfg_domain_t bad_domains[] = {
        { "tele-metry", check_ok, apply_nothing, NULL, false },                  /* not a name's character */
        { "telemetry_of_the_whole_device_123", check_ok, apply_nothing, NULL, false },   /* 33: too long */
        { "mqtt", check_ok, apply_nothing, NULL, false },          /* the client's */
        { "Telemetry", check_ok, apply_nothing, NULL, false },
        { "{telemetry", check_ok, apply_nothing, NULL, false },                  /* past 'z' */
        { "tele`metry", check_ok, apply_nothing, NULL, false },                  /* before 'a' */
        { "telemetry{", check_ok, apply_nothing, NULL, false },
        { "tele/metry", check_ok, apply_nothing, NULL, false },                  /* before '0' */
        { "tele:metry", check_ok, apply_nothing, NULL, false },                  /* past '9' */
        { NULL, check_ok, apply_nothing, NULL, false },
        { "telemetry", NULL, apply_nothing, NULL, false },
        { "telemetry", check_ok, NULL, NULL, false },
    };
    iotc_cfg_domain_t d;
    int i;

    reg_defaults();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    scfg.domains = &d;
    for (size_t k = 0; k < sizeof(bad_domains) / sizeof(bad_domains[0]); k++) {
        d = bad_domains[k];
        TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_cfg_simple_init(&simple, &client, &scfg));
    }
    i = last_log("reg.failed");
    TEST_ASSERT_EQUAL_STRING("config", fake_pal_log_str(&pal, i, "why"));
    TEST_ASSERT_EQUAL_STRING("telemetry", fake_pal_log_str(&pal, i, "section"));
    for (size_t k = 0; k <= IOTC_CFG_SIMPLE_DOMAINS_MAX; k++) {
        static char names[IOTC_CFG_SIMPLE_DOMAINS_MAX + 1][8];
        snprintf(names[k], sizeof(names[k]), "d%u", (unsigned int)k);
        domains[k] = (iotc_cfg_domain_t){ names[k], check_ok, apply_nothing, NULL, false };
    }
    scfg.domains = domains;
    scfg.n_domains = IOTC_CFG_SIMPLE_DOMAINS_MAX + 1U;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_cfg_simple_init(&simple, &client, &scfg));
    scfg.n_domains = IOTC_CFG_SIMPLE_DOMAINS_MAX;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_cfg_simple_init(&simple, &client, &scfg));
    domains[0] = (iotc_cfg_domain_t){ "telemetry", check_ok, apply_nothing, NULL, false };
}

static void test_topics_over_the_profiles_limits_fail_at_start(void)
{
    /* Topics of at most 24 bytes: the module's are longer. */
    static const iotc_profile_t tight = { 24, 7, 128, 0, UINT16_MAX, 4096, NULL, 0 };
    int i;

    reg_defaults();
    cfg.profile = &tight;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_cfg_simple_init(&simple, &client, &scfg));
    i = last_log("reg.failed");
    TEST_ASSERT_EQUAL_STRING("too_large", fake_pal_log_str(&pal, i, "why"));
    TEST_ASSERT_EQUAL_STRING("topic", fake_pal_log_str(&pal, i, "section"));
}

/* --- Registration waits for it (REG-6, REG-8) ------------------------------------ */

static void test_registration_waits_for_its_subscription_too(void)
{
    uint16_t ack_id;
    uint16_t config_id;

    connected_with_reg();
    config_id = sent_sub(0x80, TOPIC_CONFIG);
    ack_id = sent_sub(0x80, TOPIC_ACK);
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
}

static void test_it_subscribes_again_after_a_lost_session(void)
{
    uint16_t ack_id;
    uint16_t config_id;

    registered();
    lose();
    reconnect(false);
    config_id = sent_sub(0x80, TOPIC_CONFIG);
    ack_id = sent_sub(0x80, TOPIC_ACK);
    fake_broker_suback(&pal, ack_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());
    fake_broker_suback(&pal, config_id, 0, NULL);
    (void)settle();
    (void)registration();
}

#if !IOTC_MQTT_V311   /* MQTT 3.1.1 has no Maximum Packet Size: the SUBSCRIBE goes */
/* Failures of the model's subscription among the events since n_events was 0. */
static unsigned int unsent(const char *filter)
{
    unsigned int n = 0;

    for (unsigned int i = 0; i < n_events; i++) {
        n += events[i].type == IOTC_EV_SUBSCRIBED && !events[i].u.subscription.ok &&
             strcmp(events[i].u.subscription.sub->filter, filter) == 0;
    }
    return n;
}

static void test_a_subscription_over_the_servers_limit_is_said_once_and_tried_on_the_next_connection(void)
{
    connected_with_reg();
    (void)sent_sub(0x80, TOPIC_CONFIG);
    (void)sent_sub(0x80, TOPIC_ACK);
    lose();
    n_events = 0;
    reconnect_max(false, 20);   /* a SUBSCRIBE larger than the server takes: it can't be sent */
    TEST_ASSERT_EQUAL_UINT(1, unsent(TOPIC_CONFIG));
    for (int i = 0; i < 100; i++) {
        pal.now_ms += 100U;
        (void)settle();
    }
    TEST_ASSERT_EQUAL_UINT(1, unsent(TOPIC_CONFIG));   /* not again on this connection: it can't pass (MQTT-11) */
    unsigned int said = 0;
    for (int at = fake_pal_find_log(&pal, "reg.failed"); at >= 0; at = fake_pal_find_log_from(&pal, "reg.failed", at + 1)) {
        TEST_ASSERT_EQUAL_STRING("server_too_small", fake_pal_log_str(&pal, at, "why"));
        said++;
    }
    TEST_ASSERT_EQUAL_UINT(2, said);   /* once for the model's, once for registration's */
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    lose();
    reconnect(false);   /* the next tries */
    (void)sent_sub(0x80, TOPIC_CONFIG);
}
#endif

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

/* A module attached before the others that fills the client's command
 * queue from its connected hook, as a module with many subscriptions may. */
static char hog_filters[IOTC_COMMAND_QUEUE_LEN][16];
static struct {
    iotc_sub_t sub;
} hog_subs[IOTC_COMMAND_QUEUE_LEN];

static void hog_connected(iotc_module_t *m, bool session_present)
{
    (void)m, (void)session_present;
    for (int i = 0; i < IOTC_COMMAND_QUEUE_LEN; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &hog_subs[i].sub));
    }
}

static iotc_module_t hog = { "hog", hog_connected, NULL, NULL, NULL, NULL, false, false };

static void attach_hog_and_reg(void)
{
    for (int i = 0; i < IOTC_COMMAND_QUEUE_LEN; i++) {
        (void)snprintf(hog_filters[i], sizeof(hog_filters[i]), "hog/%d", i);
        hog_subs[i].sub = sub_on(hog_filters[i], 0);
    }
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_attach(&client, &hog));
    attach_reg();
}

/* Every SUBSCRIBE sent since the last look, granted; whether one was the
 * model's. */
static bool grant_subscribes(void)
{
    fake_packet_t k;
    bool config = false;

    while (fake_broker_next(&pal, &sent_pos, &k)) {
        uint16_t packet_id = 0;
        char filter[128];
        uint8_t options;

        if (k.type != 0x80) {
            continue;
        }
        TEST_ASSERT_TRUE(fake_broker_parse_sub(&k, &packet_id, filter, sizeof(filter), &options));
        config = config || strcmp(filter, TOPIC_CONFIG) == 0;
        fake_broker_suback(&pal, packet_id, 0, NULL);
    }
    return config;
}

static void test_a_subscription_the_full_queue_couldnt_take_is_asked_for_again(void)
{
    bool config = false;
    uint32_t from;

    reg_defaults();
    after_init = attach_hog_and_reg;
    connected();
    from = pal.now_ms;
    for (int i = 0; i < 20 && !config; i++) {
        config = grant_subscribes();
        TEST_ASSERT_TRUE(!config || pal.now_ms - from >= 100U);   /* not before the retry time */
        (void)settle();
        pal.now_ms += 50U;
        (void)settle();
    }
    TEST_ASSERT_TRUE(config);
    (void)grant_subscribes();
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERING, iotc_reg_state(&reg));
}

static void test_a_subscription_lost_with_the_connection_is_asked_for_on_the_next(void)
{
    connected_with_reg();
    (void)sent_sub(0x80, TOPIC_CONFIG);   /* no SUBACK: the connection goes first */
    (void)sent_sub(0x80, TOPIC_ACK);
    lose();
    reconnect(false);
    (void)sent_sub(0x80, TOPIC_CONFIG);   /* once: the lost one isn't asked for again as well */
    (void)sent_sub(0x80, TOPIC_ACK);
    TEST_ASSERT_TRUE(nothing_more_sent());
    pal.now_ms += 1000U;
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());
}

#if !IOTC_MQTT_V311   /* MQTT 5's CONNACK only */
static void attach_reg_and_connect_without_wildcards(void)
{
    static const uint8_t no_wildcards[] = { 0x28, 0x00 };

    reg_defaults();
    after_init = attach_reg;
    connected_with_limits(no_wildcards, sizeof(no_wildcards));
}

static void test_a_server_without_wildcards_is_a_refusal_said_once(void)
{
    fake_packet_t k;
    uint16_t ack_id = 0;

    attach_reg_and_connect_without_wildcards();
    TEST_ASSERT_EQUAL_STRING("no_wildcards", fake_pal_log_str(&pal, fake_pal_find_log(&pal, "reg.failed"), "why"));
    ack_id = sent_sub(0x80, TOPIC_ACK);   /* registration's own, not the model's config/+ */
    TEST_ASSERT_TRUE(nothing_more_sent());
    fake_broker_suback(&pal, ack_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REFUSED, iotc_reg_state(&reg));
    unsigned int logs = pal.n_log;
    for (int i = 0; i < 100; i++) {
        pal.now_ms += 100U;
        (void)settle();
    }
    TEST_ASSERT_FALSE(fake_broker_next(&pal, &sent_pos, &k));   /* nothing asked for again */
    TEST_ASSERT_EQUAL_UINT(logs, pal.n_log);                    /* nor said again */
}
#endif

/* MQTT-11: the model's subscription, not allowed by the server's CONNACK,
 * can't pass on that connection: said once, and asked for only on the next. */
static void test_a_subscription_the_server_doesnt_allow_is_said_once_and_tried_on_the_next_connection(void)
{
    connected_with_reg();
    (void)sent_sub(0x80, TOPIC_CONFIG);
    (void)sent_sub(0x80, TOPIC_ACK);
    sub_failed_in_client(&simple.m, &simple.sub, IOTC_FAIL_NOT_ALLOWED);
    int at = last_log("reg.failed");
    TEST_ASSERT_EQUAL_STRING("not_allowed", fake_pal_log_str(&pal, at, "why"));
    TEST_ASSERT_EQUAL_STRING("topic", fake_pal_log_str(&pal, at, "section"));
    for (int i = 0; i < 100; i++) {
        pal.now_ms += 100U;
        (void)settle();
    }
    TEST_ASSERT_TRUE(nothing_more_sent());                 /* not asked for again */
    TEST_ASSERT_EQUAL_INT(at, last_log("reg.failed"));     /* said once */
    lose();
    reconnect(false);   /* the next tries */
    (void)sent_sub(0x80, TOPIC_CONFIG);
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

/* --- Configuration (CFG-1 to CFG-5, CFG-8) --------------------------------------- */

static void send_domain(const char *domain, const char *json)
{
    char topic[96];

    snprintf(topic, sizeof(topic), "c2d/" SERIAL "/config/%s", domain);
    fake_broker_publish(&pal, topic, json, strlen(json), 0, 0);
}

/* The acknowledgement that went next, for domain, is expected. */
static void acked(const char *domain, const char *expected)
{
    char topic[96];
    fake_publish_t p = sent_publish();

    snprintf(topic, sizeof(topic), "d2c/" SERIAL "/config/%s/ack", domain);
    TEST_ASSERT_EQUAL_STRING(topic, p.topic);
    TEST_ASSERT_EQUAL_UINT8(0, p.qos);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(strlen(expected), p.payload_len, expected);
    TEST_ASSERT_EQUAL_MEMORY_MESSAGE(expected, p.payload, p.payload_len, expected);
}

static void handle(const char *domain, const char *json)
{
    send_domain(domain, json);
    (void)settle();
}

static void test_the_debug_domain_sets_log_levels_now(void)
{
    registered();
    handle("debug", vectors_configDebug[0].json);   /* default info, reg debug */
    acked("debug", vectors_configAck[0].json);       /* version 7, applied */
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_INFO, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_CORE));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_INFO, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_IDENTITY));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_DEBUG, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_REG));
    TEST_ASSERT_EQUAL_INT(IOTC_CFG_APPLIED, last_config()->result);
    TEST_ASSERT_EQUAL_STRING("debug", last_config()->domain);
    TEST_ASSERT_EQUAL_STRING("7", last_config()->version);

    /* The whole of the levels: what it leaves out goes back to the build's. */
    handle("debug", "{\"v\":1,\"version\":\"8\",\"settings\":{\"level\":{\"core\":\"off\"}}}");
    acked("debug", "{\"v\":1,\"version\":\"8\",\"result\":\"applied\"}");
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_LEVEL_OFF, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_CORE));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_LEVEL, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_REG));
}

static void test_a_debug_domain_with_any_part_wrong_is_refused_whole(void)
{
    static const char *const bad[][2] = {
        { "{\"level\":{\"default\":\"warn\",\"tls\":\"debug\"}}", "unknown log module" },
        { "{\"level\":{\"default\":\"warn\",\"core\":\"loud\"}}", "not a log level" },
        { "{\"level\":{\"default\":\"warn\",\"core\":3}}", "not a log level" },
        { "{\"level\":{\"default\":\"warn\"},\"trace\":true}", "unknown setting" },
    };

    registered();
    for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
        char json[160];
        char expected[160];
        snprintf(json, sizeof(json), "{\"v\":1,\"version\":\"9\",\"settings\":%s}", bad[k][0]);
        snprintf(expected, sizeof(expected), "{\"v\":1,\"version\":\"9\",\"result\":\"refused\",\"reason\":\"%s\"}",
                 bad[k][1]);
        handle("debug", json);
        acked("debug", expected);
        TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_LOG_LEVEL, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_CORE), json);
        TEST_ASSERT_EQUAL_STRING(bad[k][1], last_config()->reason);
    }
}

static void test_the_mqtt_domain_applies_from_the_next_connection(void)
{
    iotc_mqtt_settings_t s;

    registered();
    handle("mqtt", vectors_configMqtt[0].json);       /* keep_alive_s 300 */
    acked("mqtt", vectors_configAck[1].json);         /* version 3, applied_next_connection */
    TEST_ASSERT_EQUAL_UINT16(3600, client.cfg.keep_alive_s);   /* this connection's, unchanged */
    iotc_module_mqtt_settings(&client, &s);
    TEST_ASSERT_EQUAL_UINT16(300, s.keep_alive_s);
    TEST_ASSERT_EQUAL_UINT32(cfg.backoff.base_ms, s.backoff.base_ms);   /* left out: the default */
    TEST_ASSERT_EQUAL_UINT32(REFUSED_MS, s.backoff.refused_ms);

    handle("mqtt", "{\"v\":1,\"version\":\"4\",\"settings\":{\"backoff\":{\"base_ms\":2000,\"max_ms\":600000}}}");
    acked("mqtt", "{\"v\":1,\"version\":\"4\",\"result\":\"applied_next_connection\"}");
    iotc_module_mqtt_settings(&client, &s);
    TEST_ASSERT_EQUAL_UINT16(3600, s.keep_alive_s);   /* left out this time: the default again */
    TEST_ASSERT_EQUAL_UINT32(2000, s.backoff.base_ms);
    TEST_ASSERT_EQUAL_UINT32(600000, s.backoff.max_ms);

    /* The refused delay's largest limit (CONN-10). */
    handle("mqtt", "{\"v\":1,\"version\":\"5\",\"settings\":{\"backoff\":{\"max_ms\":600000,\"refused_max_ms\":7200000}}}");
    acked("mqtt", "{\"v\":1,\"version\":\"5\",\"result\":\"applied_next_connection\"}");
    iotc_module_mqtt_settings(&client, &s);
    TEST_ASSERT_EQUAL_UINT32(7200000, s.backoff.refused_max_ms);

    lose();
    reconnect(false);
    TEST_ASSERT_EQUAL_UINT32(600000, client.cfg.backoff.max_ms);
}

static void test_an_mqtt_domain_out_of_its_limits_is_refused_whole(void)
{
    static const char *const bad[][2] = {
        { "{\"keep_alive_s\":10}", "out of range" },
        { "{\"keep_alive_s\":300,\"backoff\":{\"base_ms\":50}}", "out of range" },
        { "{\"keep_alive_s\":\"300\"}", "out of range" },
        { "{\"backoff\":{\"base_ms\":60000,\"max_ms\":1000}}", "base_ms over max_ms" },
        { "{\"backoff\":{\"refused_ms\":7200000,\"refused_max_ms\":3600000}}", "refused_ms over refused_max_ms" },
        { "{\"backoff\":{\"refused_max_ms\":86400001}}", "out of range" },
        { "{\"backoff\":{\"stable_ms\":1000}}", "unknown setting" },
        { "{\"will\":true}", "unknown setting" },
    };
    iotc_mqtt_settings_t before;
    iotc_mqtt_settings_t after;

    registered();
    iotc_module_mqtt_settings(&client, &before);
    for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
        char json[160];
        char expected[160];
        snprintf(json, sizeof(json), "{\"v\":1,\"version\":\"5\",\"settings\":%s}", bad[k][0]);
        snprintf(expected, sizeof(expected), "{\"v\":1,\"version\":\"5\",\"result\":\"refused\",\"reason\":\"%s\"}",
                 bad[k][1]);
        handle("mqtt", json);
        acked("mqtt", expected);
        iotc_module_mqtt_settings(&client, &after);
        TEST_ASSERT_EQUAL_UINT16_MESSAGE(before.keep_alive_s, after.keep_alive_s, json);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(before.backoff.base_ms, after.backoff.base_ms, json);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(before.backoff.max_ms, after.backoff.max_ms, json);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(before.backoff.refused_ms, after.backoff.refused_ms, json);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(before.backoff.refused_max_ms, after.backoff.refused_max_ms, json);
    }
}

static void test_a_domain_no_handler_owns_is_refused_as_unknown(void)
{
    registered();
    handle("lights", "{\"v\":1,\"version\":\"2\",\"settings\":{\"on\":true}}");
    acked("lights", vectors_configAck[2].json);   /* version 2, refused, unknown domain */
    TEST_ASSERT_EQUAL_INT(IOTC_CFG_REFUSED, last_config()->result);
}

static void test_the_applications_domain_and_its_version_in_the_next_registration(void)
{
    fake_publish_t p;

    registered();
    handle("telemetry", vectors_configDomain[0].json);   /* version 12, interval_s 60 */
    acked("telemetry", "{\"v\":1,\"version\":\"12\",\"result\":\"applied\"}");
    TEST_ASSERT_EQUAL_UINT(1, applied);
    TEST_ASSERT_EQUAL_STRING("12", applied_version);   /* the domain is told it (FWD-30) */
    TEST_ASSERT_EQUAL_UINT32(60, interval_s);

    refuse_with = "interval too short";
    handle("telemetry", "{\"v\":1,\"version\":\"13\",\"settings\":{\"interval_s\":1}}");
    acked("telemetry", "{\"v\":1,\"version\":\"13\",\"result\":\"refused\",\"reason\":\"interval too short\"}");
    TEST_ASSERT_EQUAL_UINT(1, applied);   /* refused: nothing applied */

    lose();
    reconnect(false);
    subacks();
    p = registration();
    TEST_ASSERT_NOT_NULL(strstr((const char *)p.payload, "\"config\":{\"debug\":\"0\",\"mqtt\":\"0\",\"telemetry\":\"12\"}"));
}

/* REG-13: held, the gate shut, the cloud still configures the device;
 * refused, it doesn't. */
static void test_held_it_takes_domains_and_refused_it_doesnt(void)
{
    connected_with_reg();
    subacks();
    (void)registration();
    ack(req, "hold", NULL);
    handle("telemetry", vectors_configDomain[0].json);   /* version 12, interval_s 60 */
    acked("telemetry", "{\"v\":1,\"version\":\"12\",\"result\":\"applied\"}");
    TEST_ASSERT_EQUAL_UINT32(60, interval_s);
    TEST_ASSERT_EQUAL_INT(IOTC_E_GATED, iotc_publish(&client, &msg, NULL));

    lose();
    reconnect(false);
    subacks();
    (void)registration();
    ack(req, "refused", "not served");
    handle("telemetry", "{\"v\":1,\"version\":\"13\",\"settings\":{\"interval_s\":30}}");
    TEST_ASSERT_EQUAL_STRING("not_registered", fake_pal_log_str(&pal, last_log("reg.ignored"), "why"));
    TEST_ASSERT_EQUAL_UINT32(60, interval_s);
}

static void test_a_message_that_isnt_a_domain_is_ignored_or_refused(void)
{
    registered();
    pal.n_log = 0;
    handle("debug", "{\"v\":1,\"settings\":{}}");   /* no version: nothing to answer with */
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_STRING("invalid", fake_pal_log_str(&pal, last_log("reg.ignored"), "why"));
    handle("debug", "{\"v\":1,\"version\":\"a b\",\"settings\":{}}");
    TEST_ASSERT_TRUE(nothing_more_sent());

    handle("debug", "{\"v\":2,\"version\":\"7\",\"settings\":{}}");
    acked("debug", "{\"v\":1,\"version\":\"7\",\"result\":\"refused\",\"reason\":\"not a configuration domain\"}");
    handle("debug", "{\"v\":1,\"version\":\"7\",\"settings\":3}");
    acked("debug", "{\"v\":1,\"version\":\"7\",\"result\":\"refused\",\"reason\":\"not a configuration domain\"}");
}

static void test_acknowledgements_wait_for_room_and_their_queue_has_a_limit(void)
{
    static const char json[] = "{\"v\":1,\"version\":\"1\",\"settings\":{}}";

    registered();
    pal.n_log = 0;
    for (unsigned int i = 0; i < IOTC_CFG_SIMPLE_ACK_QUEUE + 1U; i++) {
        send_domain("telemetry", json);   /* all in one read */
    }
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(IOTC_CFG_SIMPLE_ACK_QUEUE + 1U, applied);
#if IOTC_MQTT_V311
    /* coreMQTT 2.3.1 handles one packet for each read: each
     * acknowledgement goes in the step its domain came in. */
    acked("telemetry", "{\"v\":1,\"version\":\"1\",\"result\":\"applied\"}");
#else
    /* coreMQTT 5 handles them all in one read: one finds no room. */
    TEST_ASSERT_EQUAL_STRING("acks_full", fake_pal_log_str(&pal, last_log("reg.ignored"), "why"));
#endif
    for (unsigned int i = 0; i < IOTC_CFG_SIMPLE_ACK_QUEUE; i++) {
        acked("telemetry", "{\"v\":1,\"version\":\"1\",\"result\":\"applied\"}");
    }
    TEST_ASSERT_TRUE(nothing_more_sent());
}

/* --- Configuration kept across a restart (CFG-6) ------------------------------- */

/* The device restarts: the PAL's store survives, nothing else. Then the
 * test may change the module's configuration before restart_connect(). */
static void restart_prepare(void)
{
    fake_store_t store = pal.store;

    setUp();
    pal.store = store;
    reg_defaults();
}

static void restart_connect(void)
{
    after_init = attach_reg;
    connected();
}

static void restart(void)
{
    restart_prepare();
    restart_connect();
}

/* The config section of the next registration, after the SUBACKs. */
static bool registers_versions(const char *expected)
{
    fake_publish_t p;

    subacks();
    p = registration();
    return strstr((const char *)p.payload, expected) != NULL;
}

static void test_a_domain_applied_is_kept_and_applied_again_after_a_restart(void)
{
    size_t len = 0;
    int i;

    registered();
    handle("telemetry", vectors_configDomain[0].json);   /* version 12, interval_s 60 */
    acked("telemetry", "{\"v\":1,\"version\":\"12\",\"result\":\"applied\"}");
    TEST_ASSERT_FALSE(last_config()->restored);
    handle("mqtt", vectors_configMqtt[0].json);          /* version 3, keep_alive_s 300 */
    acked("mqtt", vectors_configAck[1].json);
    TEST_ASSERT_NOT_NULL(fake_pal_record(&pal, "telemetry", &len));
    TEST_ASSERT_EQUAL_size_t(16U + strlen(vectors_configDomain[0].json), len);
    TEST_ASSERT_EQUAL_MEMORY("IOTC\x01\0\0\0", fake_pal_record(&pal, "telemetry", &len), 8);

    restart();
    TEST_ASSERT_EQUAL_UINT(1, applied);
    TEST_ASSERT_EQUAL_UINT32(60, interval_s);
    TEST_ASSERT_EQUAL_STRING("12", applied_version);
    TEST_ASSERT_EQUAL_UINT16(300, client.cfg.keep_alive_s);   /* from the first connection */
    TEST_ASSERT_EQUAL_UINT(2, n_cfg_events);
    TEST_ASSERT_TRUE(last_config()->restored);
    TEST_ASSERT_EQUAL_STRING("telemetry", last_config()->domain);
    TEST_ASSERT_EQUAL_INT(IOTC_CFG_APPLIED, last_config()->result);
    i = fake_pal_find_log(&pal, "cfg.restored");
    TEST_ASSERT_EQUAL_STRING("mqtt", fake_pal_log_str(&pal, i, "domain"));
    TEST_ASSERT_EQUAL_STRING("applied_next_connection", fake_pal_log_str(&pal, i, "cfg_result"));
    TEST_ASSERT_NULL(fake_pal_log_field(&pal, i, "why"));
    TEST_ASSERT_TRUE(registers_versions("\"config\":{\"debug\":\"0\",\"mqtt\":\"3\",\"telemetry\":\"12\"}"));
}

static void test_the_debug_domain_and_a_domain_not_kept_are_not_kept(void)
{
    size_t len;

    registered();
    domains[0].not_kept = true;
    handle("debug", vectors_configDebug[0].json);
    acked("debug", vectors_configAck[0].json);
    handle("telemetry", vectors_configDomain[0].json);
    acked("telemetry", "{\"v\":1,\"version\":\"12\",\"result\":\"applied\"}");
    domains[0].not_kept = false;
    TEST_ASSERT_NULL(fake_pal_record(&pal, "debug", &len));
    TEST_ASSERT_NULL(fake_pal_record(&pal, "telemetry", &len));
    TEST_ASSERT_EQUAL_UINT(0, pal.store.writes);

    restart();
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_LEVEL, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_REG));
}

static void test_the_version_already_kept_is_not_written_again(void)
{
    registered();
    handle("telemetry", vectors_configDomain[0].json);
    acked("telemetry", "{\"v\":1,\"version\":\"12\",\"result\":\"applied\"}");
    handle("telemetry", vectors_configDomain[0].json);   /* the acknowledgement was lost */
    acked("telemetry", "{\"v\":1,\"version\":\"12\",\"result\":\"applied\"}");
    TEST_ASSERT_EQUAL_UINT(1, pal.store.writes);
    handle("telemetry", "{\"v\":1,\"version\":\"13\",\"settings\":{\"interval_s\":30}}");
    acked("telemetry", "{\"v\":1,\"version\":\"13\",\"result\":\"applied\"}");
    TEST_ASSERT_EQUAL_UINT(2, pal.store.writes);

    restart();   /* restored: kept, so the same version again isn't written either */
    TEST_ASSERT_EQUAL_UINT32(30, interval_s);
    (void)registers_versions("\"telemetry\":\"13\"");
    ack(req, "stored", NULL);
    handle("telemetry", "{\"v\":1,\"version\":\"13\",\"settings\":{\"interval_s\":30}}");
    acked("telemetry", "{\"v\":1,\"version\":\"13\",\"result\":\"applied\"}");
    TEST_ASSERT_EQUAL_UINT(2, pal.store.writes);
}

/* Damaged records: each is erased, its domain left on its defaults at
 * version 0, and the log says why. */
static void test_a_damaged_record_is_erased_and_its_domain_starts_on_its_defaults(void)
{
    static uint8_t big[FAKE_PAL_RECORD];
    size_t len = 0;
    int i;

    registered();
    handle("telemetry", vectors_configDomain[0].json);
    acked("telemetry", "{\"v\":1,\"version\":\"12\",\"result\":\"applied\"}");
    TEST_ASSERT_NOT_NULL(fake_pal_record(&pal, "telemetry", &len));
    memcpy(big, fake_pal_record(&pal, "telemetry", &len), len);
    big[len - 2U] ^= 1U;                                     /* a write cut short */
    fake_pal_put_record(&pal, "telemetry", big, len);
    memset(big, 0, sizeof(big));
    fake_pal_put_record(&pal, "mqtt", "{\"v\":1}", 7);       /* no header */

    restart_prepare();
    fake_pal_put_record(&pal, "debug", big, sizeof(big));    /* not kept: never read */
    restart_connect();
    TEST_ASSERT_EQUAL_UINT(0, applied);
    TEST_ASSERT_EQUAL_UINT(0, n_cfg_events);
    TEST_ASSERT_NULL(fake_pal_record(&pal, "telemetry", &len));
    TEST_ASSERT_NULL(fake_pal_record(&pal, "mqtt", &len));
    TEST_ASSERT_NOT_NULL(fake_pal_record(&pal, "debug", &len));
    i = fake_pal_find_log(&pal, "cfg.restored");
    TEST_ASSERT_EQUAL_STRING("mqtt", fake_pal_log_str(&pal, i, "domain"));
    TEST_ASSERT_EQUAL_STRING("refused", fake_pal_log_str(&pal, i, "cfg_result"));
    TEST_ASSERT_EQUAL_STRING("invalid", fake_pal_log_str(&pal, i, "why"));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_WARN, pal.log[i].e.level);
    i = fake_pal_find_log_from(&pal, "cfg.restored", i + 1);
    TEST_ASSERT_EQUAL_STRING("telemetry", fake_pal_log_str(&pal, i, "domain"));
    TEST_ASSERT_EQUAL_STRING("crc", fake_pal_log_str(&pal, i, "why"));
    TEST_ASSERT_TRUE(registers_versions("\"config\":{\"debug\":\"0\",\"mqtt\":\"0\",\"telemetry\":\"0\"}"));

    /* One larger than the client's buffer. */
    fake_pal_put_record(&pal, "telemetry", big, sizeof(big));
    restart();
    TEST_ASSERT_EQUAL_STRING("too_large", fake_pal_log_str(&pal, fake_pal_find_log(&pal, "cfg.restored"), "why"));
    TEST_ASSERT_NULL(fake_pal_record(&pal, "telemetry", &len));
}

static void test_a_kept_domain_its_handler_now_refuses_is_erased(void)
{
    size_t len;

    registered();
    handle("telemetry", vectors_configDomain[0].json);
    acked("telemetry", "{\"v\":1,\"version\":\"12\",\"result\":\"applied\"}");

    restart_prepare();
    refuse_with = "interval too short";   /* as after a firmware update */
    restart_connect();
    TEST_ASSERT_EQUAL_UINT(0, applied);
    TEST_ASSERT_TRUE(last_config()->restored);
    TEST_ASSERT_EQUAL_INT(IOTC_CFG_REFUSED, last_config()->result);
    TEST_ASSERT_EQUAL_STRING("12", last_config()->version);
    TEST_ASSERT_EQUAL_STRING("interval too short", last_config()->reason);
    TEST_ASSERT_NULL(fake_pal_record(&pal, "telemetry", &len));
    TEST_ASSERT_EQUAL_STRING("refused", fake_pal_log_str(&pal, fake_pal_find_log(&pal, "cfg.restored"), "cfg_result"));
    TEST_ASSERT_TRUE(registers_versions("\"telemetry\":\"0\""));
}

static void test_a_failed_write_still_applies_the_domain_and_is_logged(void)
{
    int i;

    registered();
    pal.store.write_fails = IOTC_E_INTERNAL;
    handle("telemetry", vectors_configDomain[0].json);
    acked("telemetry", "{\"v\":1,\"version\":\"12\",\"result\":\"applied\"}");
    TEST_ASSERT_EQUAL_UINT(1, applied);
    i = fake_pal_find_log(&pal, "cfg.store_failed");
    TEST_ASSERT_EQUAL_STRING("telemetry", fake_pal_log_str(&pal, i, "domain"));
    TEST_ASSERT_EQUAL_INT32((int32_t)IOTC_E_INTERNAL, fake_pal_log_field(&pal, i, "error")->v.i32);

    /* Not kept, so written again when it comes again. */
    handle("telemetry", vectors_configDomain[0].json);
    acked("telemetry", "{\"v\":1,\"version\":\"12\",\"result\":\"applied\"}");
    TEST_ASSERT_EQUAL_UINT(2, pal.store.writes);

    restart();
    TEST_ASSERT_EQUAL_UINT(0, applied);
    TEST_ASSERT_TRUE(registers_versions("\"telemetry\":\"0\""));
}

static void test_without_storage_nothing_is_kept_or_logged(void)
{
    pal.store.none = true;
    registered();
    handle("telemetry", vectors_configDomain[0].json);
    acked("telemetry", "{\"v\":1,\"version\":\"12\",\"result\":\"applied\"}");
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log(&pal, "cfg.store_failed"));

    restart_prepare();
    pal.store.none = true;
    restart_connect();
    TEST_ASSERT_EQUAL_UINT(0, applied);
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log(&pal, "cfg.restored"));
    TEST_ASSERT_TRUE(registers_versions("\"telemetry\":\"0\""));
}

int main(void)
{
    after_reg_defaults = simple_defaults;
    before_reg = start_simple;
    with_config_sub = true;
    UNITY_BEGIN();
    RUN_TEST(test_init_checks_its_arguments_and_needs_the_client_started);
    RUN_TEST(test_a_model_started_after_the_client_s_first_step_is_refused);
    RUN_TEST(test_init_refuses_domains_the_contract_wont_take);
    RUN_TEST(test_topics_over_the_profiles_limits_fail_at_start);
    RUN_TEST(test_registration_waits_for_its_subscription_too);
    RUN_TEST(test_it_subscribes_again_after_a_lost_session);
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_subscription_over_the_servers_limit_is_said_once_and_tried_on_the_next_connection);
#endif
    RUN_TEST(test_a_refused_subscription_is_a_refusal);
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_server_without_wildcards_is_a_refusal_said_once);
#endif
    RUN_TEST(test_a_subscription_the_server_doesnt_allow_is_said_once_and_tried_on_the_next_connection);
    RUN_TEST(test_a_subscription_the_full_queue_couldnt_take_is_asked_for_again);
    RUN_TEST(test_a_subscription_lost_with_the_connection_is_asked_for_on_the_next);
    RUN_TEST(test_configuration_before_the_acknowledgement_is_dropped_and_logged);
    RUN_TEST(test_the_debug_domain_sets_log_levels_now);
    RUN_TEST(test_a_debug_domain_with_any_part_wrong_is_refused_whole);
    RUN_TEST(test_the_mqtt_domain_applies_from_the_next_connection);
    RUN_TEST(test_an_mqtt_domain_out_of_its_limits_is_refused_whole);
    RUN_TEST(test_a_domain_no_handler_owns_is_refused_as_unknown);
    RUN_TEST(test_the_applications_domain_and_its_version_in_the_next_registration);
    RUN_TEST(test_held_it_takes_domains_and_refused_it_doesnt);
    RUN_TEST(test_a_message_that_isnt_a_domain_is_ignored_or_refused);
    RUN_TEST(test_acknowledgements_wait_for_room_and_their_queue_has_a_limit);
    RUN_TEST(test_a_domain_applied_is_kept_and_applied_again_after_a_restart);
    RUN_TEST(test_the_debug_domain_and_a_domain_not_kept_are_not_kept);
    RUN_TEST(test_the_version_already_kept_is_not_written_again);
    RUN_TEST(test_a_damaged_record_is_erased_and_its_domain_starts_on_its_defaults);
    RUN_TEST(test_a_kept_domain_its_handler_now_refuses_is_erased);
    RUN_TEST(test_a_failed_write_still_applies_the_domain_and_is_logged);
    RUN_TEST(test_without_storage_nothing_is_kept_or_logged);
    return UNITY_END();
}
