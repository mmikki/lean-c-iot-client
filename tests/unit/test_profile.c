/* Cloud profiles (CLOUD-1, CLOUD-2, MQTT-10): AWS IoT Core's limits, and
 * how the client applies a profile's. */
#include <string.h>

#include "fixture.h"

static void test_aws_iot_cores_limits(void)
{
    const iotc_profile_t *p = iotc_profile_aws_iot();

    TEST_ASSERT_EQUAL_UINT16(256, p->topic_max);
    TEST_ASSERT_EQUAL_UINT8(7, p->slashes_max);
    TEST_ASSERT_EQUAL_UINT16(128, p->client_id_max);
    TEST_ASSERT_EQUAL_UINT16(30, p->keep_alive_min);
    TEST_ASSERT_EQUAL_UINT16(1200, p->keep_alive_max);
    TEST_ASSERT_EQUAL_UINT32(128000, p->payload_max);
    TEST_ASSERT_EQUAL_STRING("x-amzn-mqtt-ca", p->alpn);
}

static void test_aws_allows_eight_topic_levels(void)
{
    iotc_sub_t ok = sub_on("a/b/c/d/e/f/g/#", 0);
    iotc_sub_t deep = sub_on("a/b/c/d/e/f/g/h/#", 0);

    cfg.profile = iotc_profile_aws_iot();
    connected();
    msg.topic = "d2c/1/2/3/4/5/6/7";
    msg.topic_len = (uint16_t)strlen(msg.topic);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    msg.topic = "d2c/1/2/3/4/5/6/7/8";
    msg.topic_len = (uint16_t)strlen(msg.topic);
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_publish(&client, &msg, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &ok));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_subscribe(&client, &deep));
}

static void test_the_generic_profile_has_mqtts_limits_only(void)
{
    iotc_sub_t deep = sub_on("a/b/c/d/e/f/g/h/i/j/#", 0);

    connected();   /* no profile: the generic one */
    TEST_ASSERT_EQUAL_PTR(iotc_profile_generic(), client.cfg.profile);
    msg.topic = "d2c/1/2/3/4/5/6/7/8/9";
    msg.topic_len = (uint16_t)strlen(msg.topic);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &deep));
}

static void test_a_profiles_topic_length_and_payload_are_checked(void)
{
    static const iotc_profile_t small = {
        .topic_max = 10, .slashes_max = 2, .client_id_max = 20,
        .keep_alive_min = 0, .keep_alive_max = UINT16_MAX, .payload_max = 4, .alpn = NULL,
    };
    iotc_sub_t ok = sub_on("c2d/12/#", 0);
    iotc_sub_t long_filter = sub_on("c2d/12345/#", 0);   /* 11 bytes */

    cfg.profile = &small;
    connected();
    msg.topic = "d2c/123456";
    msg.topic_len = 10;
    msg.payload_len = 4;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    msg.payload_len = 5;
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_publish(&client, &msg, NULL));
    msg.payload_len = 4;
    msg.topic = "d2c/1234567";
    msg.topic_len = 11;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_publish(&client, &msg, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &ok));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_subscribe(&client, &long_filter));
}

static void test_aws_takes_client_ids_of_128_bytes(void)
{
    static char id[130];

    cfg.profile = iotc_profile_aws_iot();
    memset(id, 'x', 128);
    id[128] = '\0';
    cfg.client_id = id;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    id[128] = 'x';
    id[129] = '\0';
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_init(&client, &cfg, &pal));
    cfg.profile = NULL;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));   /* MQTT allows it */
}

/* The keep-alive CONNECT asks for, with this profile and configuration. */
static uint16_t keep_alive(const iotc_profile_t *p, uint16_t configured)
{
    fake_connect_t k;

    setUp();
    cfg.profile = p;
    cfg.keep_alive_s = configured;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    pal.resolve_result = 0;
    pal.connect_result = 0;
    (void)settle();
    TEST_ASSERT_TRUE(fake_broker_read_connect(&pal, &k));
    return k.keep_alive_s;
}

static void test_aws_keep_alives_are_as_the_server_takes_them(void)
{
    const iotc_profile_t *aws = iotc_profile_aws_iot();

    TEST_ASSERT_EQUAL_UINT16(1200, keep_alive(aws, 0));
    TEST_ASSERT_EQUAL_UINT16(30, keep_alive(aws, 1));
    TEST_ASSERT_EQUAL_UINT16(30, keep_alive(aws, 30));
    TEST_ASSERT_EQUAL_UINT16(600, keep_alive(aws, 600));
    TEST_ASSERT_EQUAL_UINT16(1200, keep_alive(aws, 1200));
    TEST_ASSERT_EQUAL_UINT16(1200, keep_alive(aws, 1201));
    TEST_ASSERT_EQUAL_UINT16(0, keep_alive(NULL, 0));     /* MQTT: no keep-alive */
    TEST_ASSERT_EQUAL_UINT16(5, keep_alive(NULL, 5));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_aws_iot_cores_limits);
    RUN_TEST(test_aws_allows_eight_topic_levels);
    RUN_TEST(test_the_generic_profile_has_mqtts_limits_only);
    RUN_TEST(test_a_profiles_topic_length_and_payload_are_checked);
    RUN_TEST(test_aws_takes_client_ids_of_128_bytes);
    RUN_TEST(test_aws_keep_alives_are_as_the_server_takes_them);
    return UNITY_END();
}
