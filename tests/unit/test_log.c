/* The log contract (LOG-2, LOG-3): its names against the enums they name,
 * the compact record against tests/log/compact.txt, which
 * scripts/log_decode.py decodes in scripts/check.sh, and the contract's
 * first event. */
#include <stdio.h>
#include <string.h>

#include "fixture.h"
#include "iotc/iotc_fwd.h"
#include "iotc/iotc_recon.h"
#include "iotc/iotc_cfg_simple.h"
#include "iotc/iotc_reg.h"
#include "iotc_log_compact.h"
#include "iotc_log_json.h"
#include "iotc_log_names.h"

typedef struct {
    uint32_t value;
    const char *name;
} named_t;

/* all: t has all the vocabulary's names, so there is none after them. */
static void names_are_(uint8_t key, const named_t *t, size_t n, bool all)
{
    for (size_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_STRING(t[i].name, iotc_log_value_name(key, t[i].value));
    }
    if (all) {
        TEST_ASSERT_NULL(iotc_log_value_name(key, t[n - 1U].value + 1U));
    }
}

static void names_are(uint8_t key, const named_t *t, size_t n)
{
    names_are_(key, t, n, true);
}

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static void test_states_reasons_and_operations_are_named_as_their_enums(void)
{
    static const named_t states[] = {
        { IOTC_IDLE, "idle" }, { IOTC_RESOLVING, "resolving" }, { IOTC_TCP_CONNECTING, "tcp_connecting" },
        { IOTC_TLS_HANDSHAKE, "tls_handshake" }, { IOTC_MQTT_CONNECTING, "mqtt_connecting" },
        { IOTC_CONNECTED, "connected" }, { IOTC_DISCONNECTING, "disconnecting" }, { IOTC_BACKOFF, "backoff" },
    };
    static const named_t reasons[] = {
        { IOTC_REASON_NONE, "none" }, { IOTC_REASON_RESOLVE, "resolve" }, { IOTC_REASON_TCP, "tcp" },
        { IOTC_REASON_TLS, "tls" }, { IOTC_REASON_TLS_VERIFY, "tls_verify" },
        { IOTC_REASON_TLS_ALERT, "tls_alert" }, { IOTC_REASON_IDENTITY, "identity" },
        { IOTC_REASON_CONNACK_REFUSED, "connack_refused" }, { IOTC_REASON_CONNACK_TIMEOUT, "connack_timeout" },
        { IOTC_REASON_LOST, "lost" }, { IOTC_REASON_PING_TIMEOUT, "ping_timeout" },
        { IOTC_REASON_SERVER_DISCONNECT, "server_disconnect" }, { IOTC_REASON_REFUSED, "refused" },
        { IOTC_REASON_APP, "app" }, { IOTC_REASON_TLS_REFUSED, "tls_refused" },
        { IOTC_REASON_TLS_MEMORY, "tls_memory" },
        { IOTC_REASON_TLS_RECORD, "tls_record" },
    };
    static const named_t operations[] = {
        { IOTC_OP_PUBLISH, "publish" }, { IOTC_OP_SUBSCRIBE, "subscribe" }, { IOTC_OP_UNSUBSCRIBE, "unsubscribe" },
    };
    static const named_t details[] = {
        { IOTC_DETAIL_NONE, "none" }, { IOTC_DETAIL_TIMEOUT, "timeout" }, { IOTC_DETAIL_ERROR, "error" },
        { IOTC_DETAIL_START, "start" }, { IOTC_DETAIL_SOCKET, "socket" }, { IOTC_DETAIL_SEND, "send" },
        { IOTC_DETAIL_HANDSHAKE, "handshake" }, { IOTC_DETAIL_REFUSED, "refused" },
        { IOTC_DETAIL_PINGRESP, "pingresp" }, { IOTC_DETAIL_DISCONNECT, "disconnect" },
        { IOTC_DETAIL_PUBACK_TIMEOUT, "puback_timeout" }, { IOTC_DETAIL_SUBACK_TIMEOUT, "suback_timeout" },
        { IOTC_DETAIL_UNSUBACK_TIMEOUT, "unsuback_timeout" }, { IOTC_DETAIL_APP, "app" },
        { IOTC_DETAIL_MQTT, "mqtt" },
        { IOTC_DETAIL_EARLY_CLOSE, "early_close" },
    };

    names_are(IOTC_KEY_STATE, states, COUNT(states));
    names_are(IOTC_KEY_REASON, reasons, COUNT(reasons));
    TEST_ASSERT_EQUAL_UINT(COUNT(reasons), IOTC_REASONS);   /* else iotc_stats_t's ended is too short */
    names_are(IOTC_KEY_OPERATION, operations, COUNT(operations));
    names_are(IOTC_KEY_DETAIL, details, COUNT(details));
}

static void test_the_registrations_names_are_its_enums(void)
{
    static const named_t states[] = {
        { IOTC_REG_OFFLINE, "offline" }, { IOTC_REG_SUBSCRIBING, "subscribing" },
        { IOTC_REG_REGISTERING, "registering" }, { IOTC_REG_REGISTERED, "registered" },
        { IOTC_REG_REFUSED, "refused" }, { IOTC_REG_HELD, "held" },
    };
    static const named_t whys[] = {
        { IOTC_REG_WHY_OTHER_REQUEST, "other_request" }, { IOTC_REG_WHY_REPEATED, "repeated" },
        { IOTC_REG_WHY_INVALID, "invalid" }, { IOTC_REG_WHY_TOO_LARGE, "too_large" },
        { IOTC_REG_WHY_SECTION, "section" }, { IOTC_REG_WHY_RANDOM, "random" },
        { IOTC_REG_WHY_SUBSCRIBE_REFUSED, "subscribe_refused" },
        { IOTC_REG_WHY_NOT_REGISTERED, "not_registered" }, { IOTC_REG_WHY_CONFIG, "config" },
        { IOTC_REG_WHY_ACKS_FULL, "acks_full" },
        { IOTC_REG_WHY_CRC, "crc" }, { IOTC_REG_WHY_NO_WILDCARDS, "no_wildcards" },
        { IOTC_REG_WHY_SERVER_TOO_SMALL, "server_too_small" }, { IOTC_REG_WHY_NOT_ALLOWED, "not_allowed" },
    };
    static const named_t cfg_results[] = {
        { IOTC_CFG_APPLIED, "applied" }, { IOTC_CFG_APPLIED_NEXT_CONNECTION, "applied_next_connection" },
        { IOTC_CFG_REFUSED, "refused" },
    };
    static const named_t results[] = { { 0, "stored" }, { 1, "refused" }, { 2, "hold" } };

    names_are(IOTC_KEY_REG_STATE, states, COUNT(states));
    names_are(IOTC_KEY_WHY, whys, COUNT(whys));
    names_are(IOTC_KEY_RESULT, results, COUNT(results));
    names_are(IOTC_KEY_CFG_RESULT, cfg_results, COUNT(cfg_results));
}

static void test_the_health_reports_names_are_its_enum(void)
{
    static const named_t whys[] = {
        { IOTC_HEALTH_WHY_START, "start" }, { IOTC_HEALTH_WHY_REGULAR, "regular" },
        { IOTC_HEALTH_WHY_PROBLEM, "problem" }, { IOTC_HEALTH_WHY_AGAIN, "again" },
        { IOTC_HEALTH_WHY_REFUSED, "refused" }, { IOTC_HEALTH_WHY_UNANSWERED, "unanswered" },
        { IOTC_HEALTH_WHY_NO_QOS1, "no_qos1" }, { IOTC_HEALTH_WHY_TOO_LARGE, "too_large" },
    };

    names_are(IOTC_KEY_HEALTH_WHY, whys, COUNT(whys));
}

static void test_the_forwarders_names_are_its_enums(void)
{
    static const named_t whys[] = {
        { IOTC_FWD_WHY_INVALID, "invalid" }, { IOTC_FWD_WHY_FILTER, "filter" },
        { IOTC_FWD_WHY_TEMPLATE, "template" }, { IOTC_FWD_WHY_PLACEHOLDER, "placeholder" },
        { IOTC_FWD_WHY_OVERLAP, "overlap" }, { IOTC_FWD_WHY_TOO_LONG, "too_long" },
        { IOTC_FWD_WHY_TOO_MANY, "too_many" }, { IOTC_FWD_WHY_DUPLICATE, "duplicate" },
        { IOTC_FWD_WHY_NAMESPACE, "namespace" }, { IOTC_FWD_WHY_WINDOW, "window" },
        { IOTC_FWD_WHY_MEMORY, "memory" }, { IOTC_FWD_WHY_MESSAGE_SIZE, "message_size" },
        { IOTC_FWD_WHY_BUILD, "build" }, { IOTC_FWD_WHY_PUBLISH_LIMIT, "publish_limit" },
    };
    static const named_t states[] = {
        { IOTC_FWD_LOCAL_IDLE, "idle" }, { IOTC_FWD_LOCAL_CONNECTING, "connecting" },
        { IOTC_FWD_LOCAL_SUBSCRIBING, "subscribing" }, { IOTC_FWD_LOCAL_READY, "ready" },
    };
    static const named_t local_whys[] = {
        { IOTC_FWD_LOCAL_WHY_NONE, "none" }, { IOTC_FWD_LOCAL_WHY_CLOSED, "closed" },
        { IOTC_FWD_LOCAL_WHY_SOCKET, "socket" }, { IOTC_FWD_LOCAL_WHY_PROTOCOL, "protocol" },
        { IOTC_FWD_LOCAL_WHY_REFUSED, "refused" }, { IOTC_FWD_LOCAL_WHY_TOO_LARGE, "too_large" },
        { IOTC_FWD_LOCAL_WHY_OVERRUN, "overrun" }, { IOTC_FWD_LOCAL_WHY_TIMEOUT, "timeout" },
        { IOTC_FWD_LOCAL_WHY_SERVER, "server" }, { IOTC_FWD_LOCAL_WHY_LIMITS, "limits" },
    };
    static const named_t causes[] = {
        { IOTC_FWD_STALL_SLOTS_FULL, "slots_full" }, { IOTC_FWD_STALL_GATED, "gated" },
        { IOTC_FWD_STALL_DISCONNECTED, "disconnected" }, { IOTC_FWD_STALL_RATE, "rate" },
        { IOTC_FWD_STALL_QOS, "qos" },
    };
    static const named_t dirs[] = { { IOTC_FWD_UP, "up" }, { IOTC_FWD_DOWN, "down" } };
    static const named_t drops[] = {
        { IOTC_FWD_DROP_QOS0_STALL, "qos0_stall" }, { IOTC_FWD_DROP_BUFFER_FULL, "buffer_full" },
        { IOTC_FWD_DROP_NO_RULE, "no_rule" }, { IOTC_FWD_DROP_BAD_TARGET, "bad_target" },
        { IOTC_FWD_DROP_TOO_LARGE, "too_large" }, { IOTC_FWD_DROP_REFUSED, "refused" },
        { IOTC_FWD_DROP_EXPIRED, "expired" },
    };

    TEST_ASSERT_EQUAL(IOTC_FWD_DROPS, COUNT(drops));
    TEST_ASSERT_EQUAL(IOTC_FWD_STALLS, COUNT(causes));
    names_are(IOTC_KEY_FWD_WHY, whys, COUNT(whys));
    names_are(IOTC_KEY_LOCAL_STATE, states, COUNT(states));
    names_are(IOTC_KEY_LOCAL_WHY, local_whys, COUNT(local_whys));
    names_are(IOTC_KEY_CAUSE, causes, COUNT(causes));
    names_are(IOTC_KEY_DIR, dirs, COUNT(dirs));
    names_are(IOTC_KEY_FWD_DROP, drops, COUNT(drops));
}

static void test_the_reconciliations_names_are_its_enums(void)
{
    static const named_t states[] = {
        { IOTC_RECON_OFFLINE, "offline" }, { IOTC_RECON_SUBSCRIBING, "subscribing" },
        { IOTC_RECON_ONLINE, "online" },
    };
    static const named_t msgs[] = {
        { RECON_STATE, "state" }, { RECON_STATE_ACK, "state_ack" }, { RECON_AUDIT, "audit" },
        { RECON_AUDIT_ACK, "audit_ack" }, { RECON_CHANGE, "change" }, { RECON_FETCH, "fetch" },
        { RECON_CONTENT, "content" },
    };
    static const named_t whys[] = {
        { IOTC_RECON_WHY_CONFIG, "config" }, { IOTC_RECON_WHY_TOO_LARGE, "too_large" },
        { IOTC_RECON_WHY_STORAGE, "storage" }, { IOTC_RECON_WHY_INITIAL, "initial" },
        { IOTC_RECON_WHY_NOT_ONLINE, "not_online" }, { IOTC_RECON_WHY_TYPE, "type" },
        { IOTC_RECON_WHY_INVALID, "invalid" }, { IOTC_RECON_WHY_APP, "app" },
        { IOTC_RECON_WHY_NO_DOMAIN, "no_domain" }, { IOTC_RECON_WHY_NO_WILDCARDS, "no_wildcards" },
        { IOTC_RECON_WHY_SERVER_TOO_SMALL, "server_too_small" }, { IOTC_RECON_WHY_NOT_ALLOWED, "not_allowed" },
        { IOTC_RECON_WHY_TOO_OFTEN, "too_often" },
    };
    static const named_t results[] = {
        { RECON_OK, "ok" }, { RECON_E_NOT_ALLOWED, "not_allowed" }, { RECON_E_CLOCK, "clock" },
        { RECON_E_DOMAIN, "domain" }, { RECON_E_SIGNATURE, "signature" }, { RECON_E_DEVICE, "device" },
        { RECON_E_EXPIRED, "expired" }, { RECON_E_LICENCE_ID, "licence_id" }, { RECON_E_INVALID, "invalid" },
        { RECON_E_FULL, "full" }, { RECON_E_STORAGE, "storage" },
    };

    names_are(IOTC_KEY_RECON_STATE, states, COUNT(states));
    names_are(IOTC_KEY_MSG, msgs, COUNT(msgs));
    names_are(IOTC_KEY_RECON_WHY, whys, COUNT(whys));
    names_are(IOTC_KEY_RECON_RESULT, results, COUNT(results));
}

/* coreMQTT's own names: its MQTT_Status_strerror() misses two. */
#define STATUS(s) { s, #s }

static void test_coremqtt_statuses_are_named_as_its_enum(void)
{
    static const named_t statuses[] = {
        STATUS(MQTTSuccess), STATUS(MQTTBadParameter), STATUS(MQTTNoMemory), STATUS(MQTTSendFailed),
        STATUS(MQTTRecvFailed), STATUS(MQTTBadResponse), STATUS(MQTTServerRefused),
        STATUS(MQTTNoDataAvailable), STATUS(MQTTIllegalState), STATUS(MQTTStateCollision),
        STATUS(MQTTKeepAliveTimeout), STATUS(MQTTNeedMoreBytes),
#if !IOTC_MQTT_V311   /* coreMQTT 2.3.1 has the first 12, numbered the same */
        STATUS(MQTTEndOfProperties), STATUS(MQTTStatusConnected), STATUS(MQTTStatusNotConnected),
        STATUS(MQTTStatusDisconnectPending), STATUS(MQTTPublishStoreFailed),
        STATUS(MQTTPublishRetrieveFailed), STATUS(MQTTEventCallbackFailed),
#endif
    };

    names_are_(IOTC_KEY_STATUS, statuses, COUNT(statuses), !IOTC_MQTT_V311);
}

static void test_every_number_and_name_is_its_own(void)
{
#define EVENT_(sym, num, name) { num, name },
#define KEY_(sym, num, name, vocab) { num, name },
    static const named_t ids[] = { IOTC_LOG_EVENTS(EVENT_) };
    static const named_t keys[] = { IOTC_LOG_KEYS(KEY_) };

    for (size_t i = 0; i < COUNT(ids); i++) {
        TEST_ASSERT_EQUAL_STRING(ids[i].name, iotc_log_event_name((uint16_t)ids[i].value));
        TEST_ASSERT_EQUAL_UINT16(ids[i].value, iotc_log_event_id(ids[i].name));
        TEST_ASSERT_NOT_NULL(iotc_log_module_name((uint8_t)(ids[i].value >> 8)));
        TEST_ASSERT_NOT_EQUAL(0, ids[i].value & 0xFFU);
    }
    for (size_t i = 0; i < COUNT(keys); i++) {
        TEST_ASSERT_EQUAL_STRING(keys[i].name, iotc_log_key_name((uint8_t)keys[i].value));
        TEST_ASSERT_EQUAL_UINT8(keys[i].value, iotc_log_key_id(keys[i].name));
        TEST_ASSERT_NOT_EQUAL(0, keys[i].value);
    }
    TEST_ASSERT_NULL(iotc_log_event_name(0x01FF));
    TEST_ASSERT_EQUAL_UINT16(0, iotc_log_event_id("conn.lost"));
    TEST_ASSERT_NULL(iotc_log_value_name(IOTC_KEY_MS, 0));   /* a key without names */
}

/* --- The compact record --------------------------------------------------- */

static FILE *samples;
static char sample_start;   /* '~' for a compact record, '{' for a JSON line */
static size_t (*writer)(char *buf, size_t cap, const iotc_log_event_t *e);

/* The next record of tests/log/compact.txt, or line of decoded.jsonl. */
static const char *next_sample(void)
{
    static char line[256];

    while (fgets(line, sizeof(line), samples) != NULL) {
        if (line[0] == sample_start) {
            line[strcspn(line, "\r\n")] = '\0';
            return line;
        }
    }
    TEST_FAIL_MESSAGE("compact.txt has fewer records than the test");
    return "";
}

static void writes(size_t cap, iotc_log_level_t level, uint16_t id, const iotc_log_field_t *f, uint8_t n)
{
    char buf[256];
    iotc_log_event_t e = { level, id, f, n };
    size_t len;

    memset(buf, 'X', sizeof(buf));
    len = writer(buf, cap, &e);
    TEST_ASSERT_EQUAL_STRING(next_sample(), buf);
    TEST_ASSERT_EQUAL_size_t(strlen(buf), len);
    TEST_ASSERT_TRUE(len < cap);
    for (size_t i = cap; i < sizeof(buf); i++) {
        TEST_ASSERT_EQUAL_CHAR('X', buf[i]);   /* nothing past cap */
    }
}

/* The samples' events, each written as the next sample expects. cap23,
 * cap20 and cap19 are the buffer sizes for the three mqtt.session samples:
 * the whole, and two cut short. */
static void sample_events(size_t cap23, size_t cap20, size_t cap19)
{
    iotc_log_field_t f[8];

    f[0] = iotc_field_u32(IOTC_KEY_VERSION, 1);
    writes(256, IOTC_LOG_INFO, IOTC_LOG_CONTRACT, f, 1);

    f[0] = iotc_field_name(IOTC_KEY_STATE, IOTC_CONNECTED);
    f[1] = iotc_field_name(IOTC_KEY_REASON, IOTC_REASON_NONE);
    writes(256, IOTC_LOG_INFO, IOTC_LOG_CONN_STATE, f, 2);

    f[0] = iotc_field_name(IOTC_KEY_STATE, IOTC_CONNECTED);
    f[1] = iotc_field_name(IOTC_KEY_REASON, IOTC_REASON_LOST);
    f[2] = iotc_field_name(IOTC_KEY_DETAIL, IOTC_DETAIL_MQTT);
    f[3] = iotc_field_name(IOTC_KEY_STATUS, MQTTRecvFailed);
    f[4] = iotc_field_i32(IOTC_KEY_ERROR, -1);
    f[5] = iotc_field_u32(IOTC_KEY_DELAY_MS, 1234);
    f[6] = iotc_field_u32(IOTC_KEY_REASON_CODE, 0);
    f[7] = iotc_field_bool(IOTC_KEY_STABLE, false);
    writes(256, IOTC_LOG_WARN, IOTC_LOG_CONN_FAILED, f, 8);

    f[0] = iotc_field_str(IOTC_KEY_HOST, "a\"b\\c\n");
    f[1] = iotc_field_u32(IOTC_KEY_MS, 12);
    writes(256, IOTC_LOG_INFO, IOTC_LOG_DNS_RESOLVED, f, 2);

    f[0] = iotc_field_name(IOTC_KEY_OPERATION, IOTC_OP_SUBSCRIBE);
    f[1] = iotc_field_u32(IOTC_KEY_REASON_CODE, 0x87);
    writes(256, IOTC_LOG_WARN, IOTC_LOG_MQTT_REFUSED, f, 2);

    /* The whole record is 22 bytes: 23 fit it; 20 fit two fields and " +";
     * 19 fit two fields, but not " +" after them, so only one. */
    f[0] = iotc_field_bool(IOTC_KEY_SESSION_PRESENT, true);
    f[1] = iotc_field_u32(IOTC_KEY_RESEND, 1);
    f[2] = iotc_field_u32(IOTC_KEY_REPUBLISH, 0);
    writes(cap23, IOTC_LOG_INFO, IOTC_LOG_MQTT_SESSION, f, 3);
    writes(cap20, IOTC_LOG_INFO, IOTC_LOG_MQTT_SESSION, f, 3);
    writes(cap19, IOTC_LOG_INFO, IOTC_LOG_MQTT_SESSION, f, 3);

    f[0] = iotc_field_u32(IOTC_KEY_MS, 7);
    f[0].key = 99;   /* numbers the contract doesn't know */
    writes(256, IOTC_LOG_DEBUG, 0x01FF, f, 1);

    f[0] = iotc_field_i32(IOTC_KEY_ERROR, INT32_MIN);
    writes(256, IOTC_LOG_WARN, IOTC_LOG_CONN_FAILED, f, 1);
}

static void test_compact_records_are_as_the_decoder_expects(void)
{
    samples = fopen(LOG_SAMPLES, "r");
    TEST_ASSERT_NOT_NULL(samples);
    sample_start = '~';
    writer = iotc_log_compact;
    sample_events(23, 20, 19);
    (void)fclose(samples);
}

/* The JSON line of each event is the line the decoder makes of its compact
 * record (scripts/log_decode.py), so a device's log reads the same either
 * way. A line cut short fits a buffer of its length and the NUL. */
static void test_json_lines_are_as_the_decoder_writes_them(void)
{
    samples = fopen(LOG_DECODED, "r");
    TEST_ASSERT_NOT_NULL(samples);
    sample_start = '{';
    writer = iotc_log_json;
    sample_events(256, sizeof("{\"level\":\"info\",\"module\":\"core\",\"event\":\"mqtt.session\","
                              "\"session_present\":true,\"resend\":1,\"truncated\":true}"),
                  sizeof("{\"level\":\"info\",\"module\":\"core\",\"event\":\"mqtt.session\","
                         "\"session_present\":true,\"truncated\":true}"));
    (void)fclose(samples);
}

static void test_a_buffer_too_small_gets_an_empty_record(void)
{
    char buf[IOTC_LOG_COMPACT_MIN];
    iotc_log_event_t e = { IOTC_LOG_INFO, IOTC_LOG_CONN_STATE, NULL, 0 };

    buf[0] = 'x';
    TEST_ASSERT_EQUAL_size_t(0, iotc_log_compact(buf, sizeof(buf) - 1U, &e));
    TEST_ASSERT_EQUAL_CHAR('\0', buf[0]);
    TEST_ASSERT_EQUAL_size_t(7, iotc_log_compact(buf, sizeof(buf), &e));
    TEST_ASSERT_EQUAL_STRING("~I 0102", buf);
}

/* --- The core ----------------------------------------------------------------- */

static void test_the_first_event_names_the_contract(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_UINT16(IOTC_LOG_CONTRACT, pal.log[0].e.id);
    TEST_ASSERT_EQUAL_UINT32(IOTC_LOG_CONTRACT_VERSION, fake_pal_log_field(&pal, 0, "version")->v.u32);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_states_reasons_and_operations_are_named_as_their_enums);
    RUN_TEST(test_the_registrations_names_are_its_enums);
    RUN_TEST(test_the_health_reports_names_are_its_enum);
    RUN_TEST(test_the_forwarders_names_are_its_enums);
    RUN_TEST(test_the_reconciliations_names_are_its_enums);
    RUN_TEST(test_coremqtt_statuses_are_named_as_its_enum);
    RUN_TEST(test_every_number_and_name_is_its_own);
    RUN_TEST(test_compact_records_are_as_the_decoder_expects);
    RUN_TEST(test_json_lines_are_as_the_decoder_writes_them);
    RUN_TEST(test_a_buffer_too_small_gets_an_empty_record);
    RUN_TEST(test_the_first_event_names_the_contract);
    return UNITY_END();
}
