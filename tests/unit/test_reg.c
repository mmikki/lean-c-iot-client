/* The registration module (REG-3 to REG-11; api-design.md, sections 5 and
 * 15, 6b), on the real core over the fake PAL and the fake broker
 * (decision 2), with a stub configuration model: test_cfg_simple.c and
 * test_recon.c have the real ones. */
#include <stdio.h>
#include <string.h>

#include "api_vectors.h"
#include "fake_identity.h"
#include "reg_fixture.h"

/* The stub model: the contract example's config section, the reconciled
 * model's announcement, and ready as model_state says. */
static iotc_reg_model_state_t model_state;
static iotc_status_t model_status;
static bool no_model;   /* the next reg_defaults() leaves the model out */

static iotc_status_t stub_config(iotc_json_writer_t *w, void *ctx)
{
    (void)ctx;
    iotc_json_str(w, "model", "recon");
    iotc_json_u32(w, "domains", 16);
    iotc_json_u32(w, "domain_bytes", 512);
    iotc_json_bool(w, "local_edits", true);
    iotc_json_u32(w, "audit_events", 32);
    iotc_json_u32(w, "max_packet", 1920);
    iotc_json_str(w, "state", "a1a061e3e9e25c1f9ffc19c037de3299");
    return model_status;
}

static iotc_reg_model_state_t stub_ready(void *ctx)
{
    (void)ctx;
    return model_state;
}

static void with_stub_model(void)
{
    if (no_model) {
        no_model = false;
        return;
    }
    rcfg.model.config = stub_config;
    rcfg.model.ready = stub_ready;
    model_state = IOTC_REG_MODEL_READY;
    model_status = IOTC_OK;
}

/* --- Starting (REG-3) ------------------------------------------------------------ */

/* The longest that the reference applications can write (write_app_section() in
 * app/iotc_ref.c and app/freertos/iotc_ref_fw.c, together), with the
 * longest names, numbers and serial number: a registration that doesn't fit
 * is never sent, and nobody hears of the device again. */
#define NAME_32 "abcdefghijklmnopqrstuvwxyz012345"   /* REF_NAME_MAX, UPD_NAME_MAX */

static iotc_status_t longest_platform(iotc_json_writer_t *w)
{
    iotc_json_str(w, "model", NAME_32);
    iotc_json_str(w, "fw", NAME_32);
    iotc_json_obj(w, "boot");
    iotc_json_str(w, "reason", "watchdog");
    iotc_json_end(w);
    return IOTC_OK;
}

static iotc_status_t longest_app(iotc_json_writer_t *w, void *ctx)
{
    (void)ctx;
    iotc_json_str(w, "version", NAME_32);
    iotc_json_str(w, "last_order", NAME_32);
    iotc_json_obj(w, "update");
    iotc_json_str(w, "id", NAME_32);
    iotc_json_str(w, "version", NAME_32);
    iotc_json_str(w, "result", "installing");
    iotc_json_bool(w, "old_changed", true);
    iotc_json_end(w);
    iotc_json_obj(w, "monitor");
    iotc_json_u32(w, "restarts", UINT32_MAX);
    iotc_json_u32(w, "silent_s", UINT32_MAX);
    iotc_json_end(w);
    return IOTC_OK;
}

static void test_the_reference_applications_longest_registration_fits(void)
{
    static const char tls[] = ",\"tls\":\"1.3\"";   /* known only once connected */
    static const iotc_reg_section_t longest[1] = { { "app", longest_app, NULL } };
    iotc_status_t status;

    fake_identity_serial = NAME_32 NAME_32;
    TEST_ASSERT_EQUAL_size_t(IOTC_SERIAL_MAX, strlen(fake_identity_serial));
    pal.device_info = longest_platform;
    reg_defaults();
    rcfg.sections = longest;
    status = iotc_init(&client, &cfg, &pal);
    fake_identity_serial = FAKE_IDENTITY_SERIAL;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, status);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_reg_init(&reg, &client, &rcfg));
    TEST_ASSERT_LESS_THAN_size_t(IOTC_REG_PAYLOAD_MAX, strlen(reg.payload) + strlen(tls));
}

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

static void test_init_refuses_section_names_the_contract_wont_take(void)
{
    static const char *const bad_sections[] = { "client", "config", "App", "9app", "a-b", "" };
    iotc_reg_section_t twice[2] = { sections[0], sections[0] };
    iotc_reg_section_t s = sections[0];
    iotc_reg_section_t no_write = { "app", NULL, NULL };
    int i;

    reg_defaults();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    s.name = NULL;
    rcfg.sections = &s;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_reg_init(&reg, &client, &rcfg));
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

    section_status = IOTC_OK;
    model_status = IOTC_E_INTERNAL;   /* the model's */
    TEST_ASSERT_EQUAL_INT(IOTC_E_INTERNAL, iotc_reg_init(&reg, &client, &rcfg));
    i = last_log("reg.failed");
    TEST_ASSERT_EQUAL_STRING("config", fake_pal_log_str(&pal, i, "section"));
}

static void test_topics_over_the_profiles_limits_fail_at_start(void)
{
    /* Topics of at most 24 bytes: the module's are longer. */
    static const iotc_profile_t tight = { 24, 7, 128, 0, UINT16_MAX, 4096, NULL, 0 };
    int i;

    reg_defaults();
    cfg.profile = &tight;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_reg_init(&reg, &client, &rcfg));
    i = last_log("reg.failed");
    TEST_ASSERT_EQUAL_STRING("topic", fake_pal_log_str(&pal, i, "section"));
}

/* --- Subscribing and registering (REG-4, REG-5, REG-9, REG-10) ------------------- */

static void test_it_subscribes_and_registers_only_after_its_suback(void)
{
    uint16_t ack_id;

    connected_with_reg();
    TEST_ASSERT_EQUAL_INT(IOTC_REG_SUBSCRIBING, iotc_reg_state(&reg));
    ack_id = sent_sub(0x80, TOPIC_ACK);
    TEST_ASSERT_TRUE(nothing_more_sent());

    fake_broker_suback(&pal, ack_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERING, iotc_reg_state(&reg));
    (void)registration();
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_TRUE(fake_pal_find_log(&pal, "reg.sent") >= 0);
}

/* The model's subscriptions, say: nothing the cloud sends once it has
 * stored the registration may be lost (REG-8). */
static void test_it_registers_only_once_the_model_is_ready(void)
{
    uint32_t from;

    connected_with_reg();
    model_state = IOTC_REG_MODEL_WAIT;
    subacks();
    from = pal.now_ms;
    run_until(from + 1000U);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_SUBSCRIBING, iotc_reg_state(&reg));
    TEST_ASSERT_TRUE(nothing_more_sent());

    model_state = IOTC_REG_MODEL_READY;
    run_until(pal.now_ms + 100U);   /* it looks again soon */
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERING, iotc_reg_state(&reg));
    (void)registration();
}

static void test_a_model_that_refuses_is_a_refusal(void)
{
    connected_with_reg();
    model_state = IOTC_REG_MODEL_REFUSED;
    subacks();
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REFUSED, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(1, count_reg(IOTC_REG_EV_REFUSED));
    TEST_ASSERT_EQUAL_STRING("subscription refused", refused_reason);
    TEST_ASSERT_EQUAL_STRING("subscribe_refused", fake_pal_log_str(&pal, last_log("reg.failed"), "why"));
    TEST_ASSERT_TRUE(nothing_more_sent());
}

static void test_without_a_model_the_config_section_is_empty(void)
{
    fake_publish_t p;

    no_model = true;
    connected_with_reg();
    subacks();
    p = registration();
    TEST_ASSERT_NOT_NULL(strstr((const char *)p.payload, "\"config\":{}"));
}

static void test_the_registration_is_the_contracts_example_byte_for_byte(void)
{
    static const uint8_t id[4] = { 0x9c, 0x1f, 0x2a, 0x07 };
    fake_publish_t p;

    TEST_ASSERT_EQUAL_UINT(2, VECTORS_REGISTRATION_N);   /* the reconciled model, then the simple */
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

static void test_it_waits_for_its_subscription_made_again_after_a_lost_session(void)
{
    uint16_t ack_id;

    registered();
    lose();
    reconnect(false);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_SUBSCRIBING, iotc_reg_state(&reg));
    ack_id = sent_sub(0x80, TOPIC_ACK);
    TEST_ASSERT_TRUE(nothing_more_sent());
    fake_broker_suback(&pal, ack_id, 0, NULL);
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
    pal.n_log = 0;
    ack(req, "stored", NULL);   /* the same word again */
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERED, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(1, count_reg(IOTC_REG_EV_REGISTERED));
    TEST_ASSERT_EQUAL_STRING("repeated", fake_pal_log_str(&pal, last_log("reg.ignored"), "why"));
    TEST_ASSERT_EQUAL_INT(-1, last_log("reg.ack"));

    ack(req, "hold", NULL);
    pal.n_log = 0;
    ack(req, "hold", "again");
    TEST_ASSERT_EQUAL_UINT(1, count_reg(IOTC_REG_EV_HELD));
    TEST_ASSERT_EQUAL_STRING("repeated", fake_pal_log_str(&pal, last_log("reg.ignored"), "why"));

    ack(req, "refused", "no");
    pal.n_log = 0;
    ack(req, "refused", "still no");
    TEST_ASSERT_EQUAL_UINT(1, count_reg(IOTC_REG_EV_REFUSED));
    TEST_ASSERT_EQUAL_STRING("no", refused_reason);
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

static void test_refused_it_says_why_keeps_the_gate_shut_and_asks_again(void)
{
    char first[9];
    uint32_t sent_at;

    connected_with_reg();
    subacks();
    (void)registration();
    sent_at = pal.now_ms;
    memcpy(first, req, sizeof(first));
    ack(req, "refused", "serial does not match the certificate");
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REFUSED, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(1, count_reg(IOTC_REG_EV_REFUSED));
    TEST_ASSERT_EQUAL_STRING("serial does not match the certificate", refused_reason);
    TEST_ASSERT_EQUAL_STRING("refused", fake_pal_log_str(&pal, last_log("reg.ack"), "result"));
    TEST_ASSERT_EQUAL_INT(IOTC_E_GATED, iotc_publish(&client, &msg, NULL));

    /* Asked again on the same connection, at the resend's pace, not after
     * the refused delay: a message can't send a device away (REG-6). */
    TEST_ASSERT_TRUE(next_registration(sent_at, 2000U) < REFUSED_MS);
    TEST_ASSERT_EQUAL_STRING(first, req);
    ack(req, "stored", NULL);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERED, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
}

static void test_refused_it_registers_on_a_later_connection_at_once(void)
{
    connected_with_reg();
    subacks();
    (void)registration();
    ack(req, "refused", "not yet");
    lose();
    TEST_ASSERT_EQUAL_UINT(0, count_reg(IOTC_REG_EV_UNREGISTERED));   /* it wasn't registered */
    reconnect(false);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_SUBSCRIBING, iotc_reg_state(&reg));
    subacks();
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERING, iotc_reg_state(&reg));
    (void)registration();
}

/* --- Held (REG-13, REG-14) ------------------------------------------------------- */

static void test_held_the_gate_stays_shut_and_it_asks_again_until_released(void)
{
    char first[9];
    uint32_t sent_at;

    connected_with_reg();
    subacks();
    (void)registration();
    sent_at = pal.now_ms;
    memcpy(first, req, sizeof(first));
    ack(req, "hold", "configuration differs");
    TEST_ASSERT_EQUAL_INT(IOTC_REG_HELD, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(1, count_reg(IOTC_REG_EV_HELD));
    TEST_ASSERT_EQUAL_STRING("configuration differs", held_reason);
    TEST_ASSERT_EQUAL_STRING("held", fake_pal_log_str(&pal, last_log("reg.state"), "reg_state"));
    TEST_ASSERT_EQUAL_STRING("hold", fake_pal_log_str(&pal, last_log("reg.ack"), "result"));
    TEST_ASSERT_EQUAL_INT(IOTC_E_GATED, iotc_publish(&client, &msg, NULL));

    (void)next_registration(sent_at, 2000U);
    TEST_ASSERT_EQUAL_STRING(first, req);
    ack(req, "stored", NULL);   /* released */
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERED, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(1, count_reg(IOTC_REG_EV_REGISTERED));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
}

static void test_a_hold_needs_no_reason_and_a_long_one_is_cut(void)
{
    char long_reason[IOTC_REG_REASON_MAX + 20];

    connected_with_reg();
    subacks();
    (void)registration();
    ack(req, "hold", NULL);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_HELD, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_STRING("(none)", held_reason);

    memset(long_reason, 'r', sizeof(long_reason) - 1U);
    long_reason[sizeof(long_reason) - 1U] = '\0';
    ack(req, "refused", long_reason);
    TEST_ASSERT_EQUAL_size_t(IOTC_REG_REASON_MAX, strlen(refused_reason));
}

static void test_a_later_word_replaces_an_earlier_one(void)
{
    uint32_t sent_at;

    registered();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    (void)sent_publish();   /* the application's */

    /* hold after stored: the gate shuts again, and it asks again. */
    sent_at = pal.now_ms;
    ack(req, "hold", "operator's hold");
    TEST_ASSERT_EQUAL_INT(IOTC_REG_HELD, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(1, count_reg(IOTC_REG_EV_HELD));
    TEST_ASSERT_EQUAL_INT(IOTC_E_GATED, iotc_publish(&client, &msg, NULL));
    TEST_ASSERT_TRUE(nothing_more_sent());   /* not at once: after its backoff */
    (void)next_registration(sent_at, IOTC_REG_RESEND_MAX_MS);

    /* refused after hold, then stored after refused. */
    ack(req, "refused", "decommissioned");
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REFUSED, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_STRING("decommissioned", refused_reason);
    ack(req, "stored", NULL);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERED, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(2, count_reg(IOTC_REG_EV_REGISTERED));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));

    /* A connection that ends while held tells the application nothing
     * more: the gate was shut already. */
    ack(req, "hold", NULL);
    lose();
    TEST_ASSERT_EQUAL_INT(IOTC_REG_OFFLINE, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(0, count_reg(IOTC_REG_EV_UNREGISTERED));
}

static void test_it_asks_again_at_one_pace_whatever_the_answer(void)
{
    static const char *const answers[] = { NULL, "hold", NULL, "refused", "hold", NULL, "hold", "refused", NULL };
    uint32_t sent_at;
    uint32_t limit = 2000U;

    connected_with_reg();
    subacks();
    (void)registration();
    sent_at = pal.now_ms;
    for (size_t n = 0; n < sizeof(answers) / sizeof(answers[0]); n++) {
        uint32_t wait;

        if (answers[n] != NULL) {
            ack(req, answers[n], "a reason");   /* an answer doesn't restart the backoff */
        }
        wait = next_registration(sent_at, limit);
        TEST_ASSERT_TRUE_MESSAGE(wait >= limit / 2U, "a resend before half the limit");
        sent_at = pal.now_ms;
        limit = limit * 2U > IOTC_REG_RESEND_MAX_MS ? IOTC_REG_RESEND_MAX_MS : limit * 2U;
    }
    TEST_ASSERT_EQUAL_UINT32(IOTC_REG_RESEND_MAX_MS, limit);
}

#if !IOTC_MQTT_V311   /* MQTT 3.1.1 has no Maximum Packet Size: the SUBSCRIBE goes */
/* Failures of the registration subscription among the events since n_events was 0. */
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
    (void)sent_sub(0x80, TOPIC_ACK);
    lose();
    n_events = 0;
    reconnect_max(false, 20);   /* a SUBSCRIBE larger than the server takes: it can't be sent */
    TEST_ASSERT_EQUAL_UINT(1, unsent(TOPIC_ACK));
    int at = last_log("reg.failed");
    TEST_ASSERT_EQUAL_STRING("server_too_small", fake_pal_log_str(&pal, at, "why"));   /* MQTT-11 */
    TEST_ASSERT_EQUAL_STRING("topic", fake_pal_log_str(&pal, at, "section"));
    for (int i = 0; i < 100; i++) {
        pal.now_ms += 100U;
        (void)settle();
    }
    TEST_ASSERT_EQUAL_UINT(1, unsent(TOPIC_ACK));   /* not again on this connection: it can't pass */
    TEST_ASSERT_EQUAL_INT(at, last_log("reg.failed"));   /* said once */
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
    lose();
    reconnect(false);   /* the next tries */
    (void)sent_sub(0x80, TOPIC_ACK);
}
#endif

#if !IOTC_MQTT_V311   /* MQTT 5's CONNACK only */
/* How many times event was logged. */
static unsigned int logged(const char *event)
{
    unsigned int n = 0;

    for (int at = fake_pal_find_log_from(&pal, event, 0); at >= 0; at = fake_pal_find_log_from(&pal, event, at + 1)) {
        n++;
    }
    return n;
}

/* A section that grows after the start, past the profile's limit: that is
 * the build's, not the server's, so too_large, tried after its backoff. */
static size_t grow_len;

static iotc_status_t write_grow(iotc_json_writer_t *w, void *ctx)
{
    static char text[IOTC_REG_PAYLOAD_MAX];

    (void)ctx;
    memset(text, 'x', grow_len);
    text[grow_len] = '\0';
    iotc_json_str(w, "blob", text);
    return IOTC_OK;
}

static void test_a_registration_grown_past_the_profiles_limit_is_too_large_not_the_servers(void)
{
    static const iotc_profile_t limited = { 128, 7, 128, 0, UINT16_MAX, 400, NULL, 0 };
    static const iotc_reg_section_t grow[1] = { { "grow", write_grow, NULL } };

    reg_defaults();
    cfg.profile = &limited;
    rcfg.sections = grow;
    rcfg.n_sections = 1;
    grow_len = 8;
    after_init = attach_reg;
    connected();
    grow_len = 150;   /* about 440 bytes: within the registration's buffer, over the profile's 400 */
    subacks();
    int at = last_log("reg.failed");
    TEST_ASSERT_EQUAL_STRING("too_large", fake_pal_log_str(&pal, at, "why"));
    TEST_ASSERT_EQUAL_UINT(1, logged("reg.failed"));
    for (int i = 0; i < 100; i++) {
        pal.now_ms += 100U;
        (void)settle();
    }
    TEST_ASSERT_TRUE(logged("reg.failed") > 1U);   /* tried again after its backoff */
    grow_len = 8;
    lose();
    reconnect(false);
    subacks();
    (void)registration();
}

/* CLOUD-8: a server too small for the registration is said once, with the
 * sizes; nothing is cut down to fit or sent again on that connection; the
 * gate stays shut; and nothing of it outlives the connection. */
static void test_a_registration_larger_than_the_server_takes_is_said_once_and_tried_on_the_next_connection(void)
{
    static const uint8_t max_200[] = { 0x27, 0x00, 0x00, 0x00, 0xC8 };   /* the registration is larger */
    fake_packet_t k;

    reg_defaults();
    after_init = attach_reg;
    connected_with_limits(max_200, sizeof(max_200));
    fake_broker_suback(&pal, sent_sub(0x80, TOPIC_ACK), 0, NULL);
    (void)settle();
    int at = last_log("reg.failed");
    TEST_ASSERT_EQUAL_STRING("server_too_small", fake_pal_log_str(&pal, at, "why"));
    TEST_ASSERT_EQUAL_UINT32(200, fake_pal_log_field(&pal, at, "limit")->v.u32);
    TEST_ASSERT_TRUE(fake_pal_log_field(&pal, at, "bytes")->v.u32 > 100U);
    unsigned int wakes = pal.wakes;
    for (int i = 0; i < 100; i++) {
        pal.now_ms += 100U;
        (void)settle();
    }
    TEST_ASSERT_FALSE(fake_broker_next(&pal, &sent_pos, &k));   /* nothing sent, nothing smaller */
    TEST_ASSERT_TRUE(pal.wakes - wakes <= 1U);                  /* not tried again on this connection */
    TEST_ASSERT_EQUAL_UINT(1, logged("reg.failed"));            /* said once */
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERING, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(0, count_reg(IOTC_REG_EV_REGISTERED));
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));   /* the device stays (REG-6) */

    lose();
    reconnect(false);   /* a server that takes it */
    subacks();
    (void)registration();
    TEST_ASSERT_EQUAL_UINT(1, logged("reg.failed"));
}

/* The limit is the server's word, so any value it may give is taken
 * safely: down to one byte, below even the topic. */
static void test_a_one_byte_limit_from_the_server_is_taken_safely(void)
{
    static const uint8_t max_1[] = { 0x27, 0x00, 0x00, 0x00, 0x01 };
    fake_packet_t k;

    reg_defaults();
    after_init = attach_reg;
    connected_with_limits(max_1, sizeof(max_1));
    for (int i = 0; i < 100; i++) {
        pal.now_ms += 100U;
        (void)settle();
    }
    TEST_ASSERT_FALSE(fake_broker_next(&pal, &sent_pos, &k));   /* not even the SUBSCRIBE fits */
    TEST_ASSERT_TRUE(logged("reg.failed") <= 1U);
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
}
#endif

/* MQTT-11: a subscription the server's CONNACK doesn't allow can't pass
 * on that connection: said once, and asked for only on the next. */
static void test_a_subscription_the_server_doesnt_allow_is_said_once_and_tried_on_the_next_connection(void)
{
    connected_with_reg();
    (void)sent_sub(0x80, TOPIC_ACK);
    sub_failed_in_client(&reg.m, &reg.sub_ack, IOTC_FAIL_NOT_ALLOWED);
    int at = last_log("reg.failed");
    TEST_ASSERT_EQUAL_STRING("not_allowed", fake_pal_log_str(&pal, at, "why"));
    TEST_ASSERT_EQUAL_STRING("topic", fake_pal_log_str(&pal, at, "section"));
    for (int i = 0; i < 100; i++) {
        pal.now_ms += 100U;
        (void)settle();
    }
    TEST_ASSERT_TRUE(nothing_more_sent());                 /* nor asked for again, nor a registration */
    TEST_ASSERT_EQUAL_INT(at, last_log("reg.failed"));     /* said once */
    lose();
    reconnect(false);   /* the next tries */
    (void)sent_sub(0x80, TOPIC_ACK);
}

static void test_a_refused_subscription_is_a_refusal(void)
{
    connected_with_reg();
    subacks_with(FAKE_SUBACK_REFUSED(0x87), 0);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REFUSED, iotc_reg_state(&reg));
    TEST_ASSERT_EQUAL_UINT(1, count_reg(IOTC_REG_EV_REFUSED));
    TEST_ASSERT_EQUAL_STRING("subscription refused", refused_reason);
    TEST_ASSERT_EQUAL_STRING("subscribe_refused", fake_pal_log_str(&pal, last_log("reg.failed"), "why"));
    run_until(pal.now_ms + 2U * REFUSED_MS);   /* the server's refusal: nothing more on this connection */
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REFUSED, iotc_reg_state(&reg));
    TEST_ASSERT_TRUE(nothing_more_sent());
}

/* The server's word, unlike the cloud's refused: the refused delay before
 * the next registration, on a later connection too. */
static void test_after_a_refused_subscription_it_registers_again_only_after_the_delay(void)
{
    uint32_t refused_at;

    connected_with_reg();
    subacks_with(FAKE_SUBACK_REFUSED(0x87), 0);
    refused_at = pal.now_ms;
    lose();
    reconnect(false);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REFUSED, iotc_reg_state(&reg));
    subacks();
    TEST_ASSERT_TRUE(nothing_more_sent());
    run_until(refused_at + REFUSED_MS - 1U);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REFUSED, iotc_reg_state(&reg));
    TEST_ASSERT_TRUE(nothing_more_sent());
    run_until(refused_at + REFUSED_MS);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERING, iotc_reg_state(&reg));
    (void)registration();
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

/* --- Nothing reaches the application before stored (REG-15) ------------------------------ */

#define TOPIC_CMD "c2d/" SERIAL "/cmd"
#define TOPIC_MAINT "c2d/" SERIAL "/maint"

static uint32_t gated_count(void)
{
    iotc_stats_t s;

    iotc_stats(&client, &s);
    return s.gated;
}

static iotc_sub_t cmd_sub;
static iotc_sub_t maint_sub;

/* The application's two subscriptions, made on this connection: commands,
 * and maintenance marked while_held. */
static void app_subscribed(void)
{
    cmd_sub = sub_on(TOPIC_CMD, 1);
    maint_sub = sub_on(TOPIC_MAINT, 1);
    maint_sub.while_held = true;
    subscribed(&cmd_sub);
    subscribed(&maint_sub);
}

/* A QoS 1 message from the cloud on topic: whether the application got it.
 * Acknowledged either way. */
static bool delivered(const char *topic, uint16_t packet_id)
{
    unsigned int before = n_rx;

    fake_broker_publish(&pal, topic, "x", 1, 1, packet_id);
    (void)settle();
    fake_packet_t k;
    do {
        TEST_ASSERT_TRUE(fake_broker_next(&pal, &sent_pos, &k));
    } while (k.type != 0x40U);   /* to its PUBACK, past what else went */
    return n_rx > before;
}

static void test_before_stored_a_message_is_acknowledged_logged_and_dropped(void)
{
    connected_with_reg();
    subacks();
    (void)registration();
    app_subscribed();

    TEST_ASSERT_FALSE(delivered(TOPIC_CMD, 1));
    TEST_ASSERT_FALSE(delivered(TOPIC_MAINT, 2));   /* not before an answer: what the broker queued */
    TEST_ASSERT_EQUAL_UINT32(2, gated_count());
    int i = last_log("mqtt.gated");
    TEST_ASSERT_TRUE(i >= 0);
    TEST_ASSERT_EQUAL_UINT32(sizeof(TOPIC_MAINT) - 1U, fake_pal_log_field(&pal, i, "topic_len")->v.u32);
    TEST_ASSERT_EQUAL_UINT32(1, fake_pal_log_field(&pal, i, "qos")->v.u32);

    ack(req, "stored", NULL);   /* the module's own message passed */
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERED, iotc_reg_state(&reg));
    TEST_ASSERT_TRUE(delivered(TOPIC_CMD, 3));
    TEST_ASSERT_TRUE(delivered(TOPIC_MAINT, 4));
    TEST_ASSERT_EQUAL_UINT32(2, gated_count());
}

static void test_held_only_maintenance_passes_and_refused_nothing(void)
{
    connected_with_reg();
    subacks();
    (void)registration();
    app_subscribed();

    ack(req, "hold", NULL);
    TEST_ASSERT_FALSE(delivered(TOPIC_CMD, 1));
    TEST_ASSERT_TRUE(delivered(TOPIC_MAINT, 2));   /* a held device's maintenance */

    ack(req, "refused", "not served");
    TEST_ASSERT_FALSE(delivered(TOPIC_MAINT, 3));

    ack(req, "hold", NULL);
    TEST_ASSERT_TRUE(delivered(TOPIC_MAINT, 4));
    ack(req, "stored", NULL);
    TEST_ASSERT_TRUE(delivered(TOPIC_CMD, 5));
    ack(req, "hold", NULL);   /* held again after stored */
    TEST_ASSERT_FALSE(delivered(TOPIC_CMD, 6));
    TEST_ASSERT_TRUE(delivered(TOPIC_MAINT, 7));
}

static void test_a_hold_ends_with_its_connection(void)
{
    connected_with_reg();
    subacks();
    (void)registration();
    app_subscribed();
    ack(req, "hold", NULL);

    lose();
    reconnect(false);   /* the client subscribes again by itself */
    TEST_ASSERT_FALSE(delivered(TOPIC_MAINT, 1));   /* not yet answered on this connection */
}

static void test_without_registration_every_message_is_delivered(void)
{
    iotc_module_t other = { "other", NULL, NULL, NULL, NULL, NULL, false, false };

    connected();
    app_subscribed();
    TEST_ASSERT_TRUE(delivered(TOPIC_CMD, 1));
    TEST_ASSERT_EQUAL_UINT32(0, gated_count());
    iotc_module_hold(&client, &other, true);   /* a hold with the gate open is none */
    TEST_ASSERT_FALSE(other.held_);
}

/* --- A message from an earlier connection (REG-8; architecture, R-16) ------------ */

/* Registered, and a QoS 1 message without its PUBACK when the connection
 * ends. Returns its packet ID. */
static uint16_t lost_with_one_unacknowledged(void)
{
    uint16_t packet_id;

    cfg.clean_session = false;
    registered();
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    packet_id = sent_publish().packet_id;
    lose();
    return packet_id;
}

/* The cloud may have held the device in between, and its broker then
 * refuses the message, or closes the connection for it. */
static void test_an_old_message_waits_until_the_registration_is_stored(void)
{
    uint16_t packet_id = lost_with_one_unacknowledged();
    fake_publish_t p;

    reconnect(true);
    (void)registration();   /* before anything else */
    TEST_ASSERT_TRUE(nothing_more_sent());
    ack(req, "hold", NULL);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT8(1, client.qos1_reserved);   /* kept, not failed */

    ack(req, "stored", NULL);
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(msg.topic, p.topic);
    TEST_ASSERT_TRUE(p.dup);
    TEST_ASSERT_EQUAL_UINT16(packet_id, p.packet_id);
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_ACKNOWLEDGED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
}

static void test_an_old_message_waits_on_a_lost_session_too(void)
{
    fake_publish_t p;

    (void)lost_with_one_unacknowledged();
    reconnect(false);
    subacks();   /* the message would have gone before the SUBSCRIBE */
    (void)registration();
    TEST_ASSERT_TRUE(nothing_more_sent());
    ack(req, "stored", NULL);
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(msg.topic, p.topic);
    TEST_ASSERT_FALSE(p.dup);
}

/* Held on one connection after the other: it goes once, after the release. */
static void test_an_old_message_waits_over_several_connections(void)
{
    (void)lost_with_one_unacknowledged();
    for (int i = 0; i < 3; i++) {
        reconnect(true);
        (void)registration();
        ack(req, "hold", NULL);
        TEST_ASSERT_TRUE(nothing_more_sent());
        lose();
    }
    reconnect(true);
    (void)registration();
    ack(req, "stored", NULL);
    TEST_ASSERT_EQUAL_STRING(msg.topic, sent_publish().topic);
    TEST_ASSERT_TRUE(nothing_more_sent());
}

int main(void)
{
    after_reg_defaults = with_stub_model;
    UNITY_BEGIN();
    RUN_TEST(test_init_checks_its_arguments_and_needs_the_client_started);
    RUN_TEST(test_the_reference_applications_longest_registration_fits);
    RUN_TEST(test_init_refuses_section_names_the_contract_wont_take);
    RUN_TEST(test_a_registration_that_cant_fit_fails_at_start_naming_its_section);
    RUN_TEST(test_topics_over_the_profiles_limits_fail_at_start);
    RUN_TEST(test_it_subscribes_and_registers_only_after_its_suback);
    RUN_TEST(test_it_registers_only_once_the_model_is_ready);
    RUN_TEST(test_a_model_that_refuses_is_a_refusal);
    RUN_TEST(test_without_a_model_the_config_section_is_empty);
    RUN_TEST(test_the_registration_is_the_contracts_example_byte_for_byte);
    RUN_TEST(test_a_platform_that_knows_nothing_leaves_its_section_out);
    RUN_TEST(test_it_resends_with_the_same_request_id_and_backoff);
    RUN_TEST(test_each_connection_has_a_new_request_id);
    RUN_TEST(test_the_gate_is_closed_until_the_registration_is_stored);
    RUN_TEST(test_every_new_connection_starts_unregistered);
    RUN_TEST(test_with_the_session_kept_it_registers_at_once);
    RUN_TEST(test_it_waits_for_its_subscription_made_again_after_a_lost_session);
    RUN_TEST(test_acknowledgements_of_another_request_or_again_change_nothing);
    RUN_TEST(test_acknowledgements_not_as_the_contract_has_them_are_ignored);
    RUN_TEST(test_refused_it_says_why_keeps_the_gate_shut_and_asks_again);
    RUN_TEST(test_refused_it_registers_on_a_later_connection_at_once);
    RUN_TEST(test_held_the_gate_stays_shut_and_it_asks_again_until_released);
    RUN_TEST(test_a_hold_needs_no_reason_and_a_long_one_is_cut);
    RUN_TEST(test_a_later_word_replaces_an_earlier_one);
    RUN_TEST(test_it_asks_again_at_one_pace_whatever_the_answer);
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_subscription_over_the_servers_limit_is_said_once_and_tried_on_the_next_connection);
#endif
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_registration_larger_than_the_server_takes_is_said_once_and_tried_on_the_next_connection);
    RUN_TEST(test_a_one_byte_limit_from_the_server_is_taken_safely);
    RUN_TEST(test_a_registration_grown_past_the_profiles_limit_is_too_large_not_the_servers);
#endif
    RUN_TEST(test_a_subscription_the_server_doesnt_allow_is_said_once_and_tried_on_the_next_connection);
    RUN_TEST(test_a_refused_subscription_is_a_refusal);
    RUN_TEST(test_after_a_refused_subscription_it_registers_again_only_after_the_delay);
    RUN_TEST(test_no_random_bytes_no_registration_until_there_are);
    RUN_TEST(test_the_state_is_logged);
    RUN_TEST(test_before_stored_a_message_is_acknowledged_logged_and_dropped);
    RUN_TEST(test_held_only_maintenance_passes_and_refused_nothing);
    RUN_TEST(test_a_hold_ends_with_its_connection);
    RUN_TEST(test_without_registration_every_message_is_delivered);
    RUN_TEST(test_an_old_message_waits_until_the_registration_is_stored);
    RUN_TEST(test_an_old_message_waits_on_a_lost_session_too);
    RUN_TEST(test_an_old_message_waits_over_several_connections);
    return UNITY_END();
}
