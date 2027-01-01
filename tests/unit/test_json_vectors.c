/* The contract's examples (api/asyncapi.yaml) against the device's JSON
 * code (D-17, api-design.md section 9): what the device sends is written
 * byte for byte as the example, and what it receives is read. The same
 * examples pass the schemas in api/check_api.py. */
#include <string.h>

#include "api_vectors.h"
#include "iotc/iotc_json.h"
#include "unity.h"

static char buf[IOTC_REG_PAYLOAD_MAX];
static iotc_json_writer_t w;
static iotc_json_t j;

void setUp(void) {}
void tearDown(void) {}

static void assert_written(const iotc_vector_t *v)
{
    size_t len;
    TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_OK, iotc_json_finish(&w, &len), v->name);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(strlen(v->json), len, v->name);
    TEST_ASSERT_EQUAL_MEMORY_MESSAGE(v->json, buf, len, v->name);
}

static void assert_str(const char *path, const char *expected)
{
    const char *s;
    size_t n;
    TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_OK, iotc_json_get_str(&j, path, &s, &n), path);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(strlen(expected), n, path);
    TEST_ASSERT_EQUAL_MEMORY_MESSAGE(expected, s, n, path);
}

static void assert_u32(const char *path, uint32_t expected)
{
    uint32_t u;
    TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_OK, iotc_json_get_u32(&j, path, &u), path);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(expected, u, path);
}

static void read_vector(const iotc_vector_t *v)
{
    TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_OK, iotc_json_parse(&j, v->json, strlen(v->json)), v->name);
    assert_u32("v", 1);
}

/* --- Sent by the device --------------------------------------------------- */

/* The registration's sections before config, as in both examples. */
static void registration_before_config(void)
{
    iotc_json_begin(&w, buf, sizeof(buf));
    iotc_json_u32(&w, "v", 1);
    iotc_json_str(&w, "req", "9c1f2a07");
    iotc_json_str(&w, "serial", "SX100-000300");
    iotc_json_obj(&w, "client");
    iotc_json_str(&w, "version", "0.12.0");
    iotc_json_str(&w, "mqtt", "5");
    iotc_json_str(&w, "tls", "1.3");
    iotc_json_u32(&w, "max_packet", 1024);
    iotc_json_end(&w);
    iotc_json_obj(&w, "platform");
    iotc_json_str(&w, "model", "sensor-x");
    iotc_json_str(&w, "fw", "1.2.0");
    iotc_json_obj(&w, "boot");
    iotc_json_u32(&w, "count", 17);
    iotc_json_str(&w, "reason", "watchdog");
    iotc_json_end(&w);
    iotc_json_end(&w);
    iotc_json_obj(&w, "app");
    iotc_json_str(&w, "version", "0.4.1");
    iotc_json_end(&w);
    iotc_json_obj(&w, "config");
}

static void test_the_registration_is_written_as_in_the_contract(void)
{
    TEST_ASSERT_EQUAL_UINT(2, VECTORS_REGISTRATION_N);
    registration_before_config();   /* the reconciled model's announcement */
    iotc_json_str(&w, "model", "recon");
    iotc_json_u32(&w, "domains", 16);
    iotc_json_u32(&w, "domain_bytes", 512);
    iotc_json_bool(&w, "local_edits", true);
    iotc_json_u32(&w, "audit_events", 32);
    iotc_json_u32(&w, "max_packet", 1920);
    iotc_json_str(&w, "state", "a1a061e3e9e25c1f9ffc19c037de3299");
    iotc_json_end(&w);
    assert_written(&vectors_registration[0]);

    registration_before_config();   /* the simple model's versions */
    iotc_json_str(&w, "debug", "0");
    iotc_json_str(&w, "mqtt", "0");
    iotc_json_str(&w, "telemetry", "0");
    iotc_json_end(&w);
    assert_written(&vectors_registration[1]);
}

static void test_configuration_acks_are_written_as_in_the_contract(void)
{
    static const char *const results[][3] = {
        { "7", "applied", NULL },
        { "3", "applied_next_connection", NULL },
        { "2", "refused", "unknown domain" },
    };
    TEST_ASSERT_EQUAL_UINT(3, VECTORS_CONFIGACK_N);
    for (unsigned int i = 0; i < VECTORS_CONFIGACK_N; i++) {
        iotc_json_begin(&w, buf, sizeof(buf));
        iotc_json_u32(&w, "v", 1);
        iotc_json_str(&w, "version", results[i][0]);
        iotc_json_str(&w, "result", results[i][1]);
        if (results[i][2] != NULL) {
            iotc_json_str(&w, "reason", results[i][2]);
        }
        assert_written(&vectors_configAck[i]);
    }
}

/* --- Received by the device ----------------------------------------------- */

static void test_registration_acks_are_read(void)
{
    TEST_ASSERT_EQUAL_UINT(3, VECTORS_REGISTRATIONACK_N);
    read_vector(&vectors_registrationAck[0]);
    assert_str("req", "9c1f2a07");
    assert_str("result", "stored");
    assert_str("time", "2026-12-08T10:00:00Z");
    read_vector(&vectors_registrationAck[1]);
    assert_str("result", "hold");
    assert_str("reason", "configuration differs");
    read_vector(&vectors_registrationAck[2]);
    assert_str("result", "refused");
    assert_str("reason", "serial does not match the certificate");
}

static void test_configuration_domains_are_read(void)
{
    bool on;
    read_vector(&vectors_configDebug[0]);
    assert_str("version", "7");
    assert_str("settings.level.default", "info");
    assert_str("settings.level.reg", "debug");

    read_vector(&vectors_configMqtt[0]);
    assert_str("version", "3");
    assert_u32("settings.keep_alive_s", 300);

    read_vector(&vectors_configDomain[0]);
    assert_str("version", "12");
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_bool(&j, "settings.enabled", &on));
    TEST_ASSERT_TRUE(on);
    assert_u32("settings.interval_s", 60);
    TEST_ASSERT_EQUAL_UINT(1, VECTORS_CONFIGDEBUG_N + VECTORS_CONFIGMQTT_N + VECTORS_CONFIGDOMAIN_N - 2U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_registration_is_written_as_in_the_contract);
    RUN_TEST(test_configuration_acks_are_written_as_in_the_contract);
    RUN_TEST(test_registration_acks_are_read);
    RUN_TEST(test_configuration_domains_are_read);
    return UNITY_END();
}
