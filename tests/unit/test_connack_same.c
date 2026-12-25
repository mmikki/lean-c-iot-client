/* The connect step's end with MQTT 5 (src/core/mqtt_conn.c, D-14) does what
 * coreMQTT's own MQTT_Connect() does: the same CONNECT, and for the same
 * CONNACK the same status and the same state (connack_same.c). The CONNACKs
 * are random, many of them damaged, from a fixed seed; fuzz_connack.c looks
 * for others. */
#include <stdio.h>
#include <string.h>

#include "connack_same.h"
#include "unity.h"

#define ROUNDS 100000U

void setUp(void)
{
}

void tearDown(void)
{
}

/* --- CONNACKs ---------------------------------------------------------------- */

static uint32_t seed = 1U;

static uint32_t rnd(uint32_t below)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % below;
}

/* CONNACK's properties, by the size of their values: a string's is 0. */
static const struct { uint8_t id, size; } property[] = {
    { 0x11, 4 }, { 0x21, 2 }, { 0x24, 1 }, { 0x25, 1 }, { 0x27, 4 }, { 0x12, 0 }, { 0x22, 2 }, { 0x1F, 0 },
    { 0x28, 1 }, { 0x29, 1 }, { 0x2A, 1 }, { 0x13, 2 }, { 0x1A, 0 }, { 0x1C, 0 }, { 0x15, 0 }, { 0x16, 0 },
    { 0x01, 1 },   /* not a CONNACK's */
};

static size_t random_connack(uint8_t *out)
{
    static const uint8_t reasons[] = { 0x00, 0x00, 0x00, 0x00, 0x80, 0x87, 0x88, 0x9C, 0x9F, 0x01, 0xFF };
    uint8_t body[110];
    size_t n = 3, h = 0;
    bool odd_length;

    body[0] = (uint8_t)(rnd(20) == 0U ? rnd(256) : rnd(2));
    body[1] = reasons[rnd(sizeof(reasons))];
    for (uint32_t i = rnd(7); i > 0U && n < 90U; i--) {
        uint32_t k = rnd(sizeof(property) / sizeof(property[0]));

        body[n++] = property[k].id;
        if (property[k].size == 0U) {
            uint8_t len = (uint8_t)rnd(6);

            body[n++] = 0;
            body[n++] = len;
            while (len-- > 0U) {
                body[n++] = (uint8_t)('a' + rnd(26));
            }
        }
        for (uint8_t b = 0; b < property[k].size; b++) {
            body[n++] = (uint8_t)(rnd(3) != 0U ? rnd(2) : rnd(256));
        }
    }
    body[2] = (uint8_t)(n - 3U);
    if (rnd(4) == 0U) {
        body[rnd((uint32_t)n)] = (uint8_t)rnd(256);   /* one byte wrong */
    }
    if (rnd(10) == 0U) {
        n = 2U + rnd((uint32_t)n - 1U);               /* cut short, the length telling so */
    }
    odd_length = rnd(20) == 0U;
    out[h++] = 0x20;
    if (odd_length) {
        out[h++] = (uint8_t)(n | 0x80U);
        out[h++] = 0;
    } else {
        out[h++] = (uint8_t)n;
    }
    memcpy(&out[h], body, n);
    return h + n;
}

static void compare(bool clean, uint32_t expiry_s, bool will)
{
    uint8_t packet[128];
    char hex[2U * sizeof(packet) + 64U];

    TEST_ASSERT_NULL_MESSAGE(connack_same_init(clean, expiry_s, will), "the start, or the CONNECT");
    connack_same_accepted = 0;
    for (uint32_t i = 0; i < ROUNDS; i++) {
        size_t len = random_connack(packet);
        const char *differs = connack_same(packet, len);

        if (differs != NULL) {
            int n = snprintf(hex, sizeof(hex), "%s, for ", differs);

            for (size_t b = 0; b < len; b++) {
                n += snprintf(&hex[n], sizeof(hex) - (size_t)n, "%02x", packet[b]);
            }
            TEST_FAIL_MESSAGE(hex);
        }
    }
    TEST_ASSERT_GREATER_THAN_UINT(ROUNDS / 20U, connack_same_accepted);          /* enough good ones, */
    TEST_ASSERT_LESS_THAN_UINT(ROUNDS - ROUNDS / 20U, connack_same_accepted);    /* and bad ones */
}

static void test_as_mqtt_connect_with_a_clean_session(void)
{
    compare(true, 0, false);
}

static void test_as_mqtt_connect_with_a_kept_session(void)
{
    compare(false, 3600, false);
}

static void test_as_mqtt_connect_with_a_will(void)
{
    compare(false, 3600, true);
}

/* A length of 6 in two bytes, and a user property that would be right if
 * the first byte were the whole length, 134: past the buffer's end. */
static void test_a_length_in_more_bytes_than_it_needs_is_refused(void)
{
    static const uint8_t packet[] = { 0x20, 0x86, 0x00, 0x00, 0x82, 0x01, 0x26, 0x00, 0x7D };

    TEST_ASSERT_NULL(connack_same_init(false, 3600, false));
    connack_same_accepted = 0;
    TEST_ASSERT_NULL(connack_same(packet, sizeof(packet)));
    TEST_ASSERT_EQUAL_UINT(0, connack_same_accepted);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_as_mqtt_connect_with_a_clean_session);
    RUN_TEST(test_as_mqtt_connect_with_a_kept_session);
    RUN_TEST(test_as_mqtt_connect_with_a_will);
    RUN_TEST(test_a_length_in_more_bytes_than_it_needs_is_refused);
    return UNITY_END();
}
