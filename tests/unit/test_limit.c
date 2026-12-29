/* What the application may publish (MQTT-12; api-design.md, section 54): a
 * reserve that goes at once, then a rate, in messages and in bytes; what
 * doesn't count; and what is said of it. */
#include <string.h>

#include "fixture.h"
#include "iotc/iotc_module.h"

#define RESERVE 600U            /* the defaults: 10 a second, 60 s of them */
#define QUIET_MS 60000U         /* without a refusal, and it is over */

static unsigned int n_over, n_within;   /* the log's lines */
static uint32_t within_count;           /* the last mqtt.within_limit's */
static iotc_module_t module;

/* The fake socket and the log are finite: emptied, the log's lines counted. */
static uint32_t drain(void)
{
    uint32_t next = settle();

    for (int i = fake_pal_find_log(&pal, "mqtt.over_limit"); i >= 0;
         i = fake_pal_find_log_from(&pal, "mqtt.over_limit", i + 1)) {
        n_over++;
    }
    for (int i = fake_pal_find_log(&pal, "mqtt.within_limit"); i >= 0;
         i = fake_pal_find_log_from(&pal, "mqtt.within_limit", i + 1)) {
        n_within++;
        within_count = fake_pal_log_field(&pal, i, "count")->v.u32;
    }
    pal.n_log = 0;
    pal.tx_len = 0;
    sent_pos = 0;
    n_events = 0;
    return next;
}

static void attach_module(void)
{
    memset(&module, 0, sizeof(module));
    module.name = "m";
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_attach(&client, &module));
}

/* Connected, without pings, which would need answers as the clock moves. */
static void begin(void)
{
    n_over = 0;
    n_within = 0;
    within_count = 0;
    cfg.keep_alive_s = 0;
    after_init = attach_module;
    connected();
    (void)drain();
}

/* msg so many times, each sent before the next: how many were taken. */
static unsigned int flood(unsigned int tries)
{
    unsigned int taken = 0;

    for (unsigned int i = 0; i < tries; i++) {
        iotc_status_t s = iotc_publish(&client, &msg, NULL);

        if (s == IOTC_OK) {
            taken++;
        } else {
            TEST_ASSERT_EQUAL_STRING("IOTC_E_RATE", iotc_status_name(s));
        }
        (void)drain();
    }
    return taken;
}

static uint32_t over_limit(void)
{
    iotc_stats_t s;

    iotc_stats(&client, &s);
    return s.over_limit;
}

/* --- How much -------------------------------------------------------------------- */

static void test_the_reserve_goes_at_once_and_then_so_many_a_second(void)
{
    begin();
    TEST_ASSERT_EQUAL_UINT(RESERVE, flood(1000));
    TEST_ASSERT_EQUAL_UINT32(400, over_limit());
    pal.now_ms += 99U;
    TEST_ASSERT_EQUAL_UINT(0, flood(5));
    pal.now_ms += 1U;
    TEST_ASSERT_EQUAL_UINT(1, flood(5));
    pal.now_ms += 1000U;
    TEST_ASSERT_EQUAL_UINT(10, flood(50));
}

/* The reserve doesn't grow over a quiet week. */
static void test_a_quiet_time_saves_no_more_than_the_reserve(void)
{
    begin();
    TEST_ASSERT_EQUAL_UINT(RESERVE, flood(700));
    pal.now_ms += 7U * 86400000U;
    TEST_ASSERT_EQUAL_UINT(RESERVE, flood(700));
}

static void test_it_holds_over_the_clocks_wrap(void)
{
    start_ms = UINT32_MAX - 500U;
    setUp();
    begin();
    TEST_ASSERT_EQUAL_UINT(RESERVE, flood(700));
    pal.now_ms += 1000U;        /* past the wrap */
    TEST_ASSERT_EQUAL_UINT(10, flood(50));
}

/* The topic's 26 bytes and the payload's count. A message goes if there is
 * anything left, and the next ones wait for what it took too much: so one
 * larger than the whole reserve can go too. */
static void test_the_bytes_have_a_limit_of_their_own(void)
{
    static uint8_t big[474];

    cfg.limit.bytes_per_s = 100;
    cfg.limit.reserve_s = 2;
    cfg.limit.messages_per_s = IOTC_NO_LIMIT;
    begin();
    TEST_ASSERT_EQUAL_UINT16(26, msg.topic_len);
    msg.payload = big;
    msg.payload_len = sizeof(big);              /* 500 of the reserve's 200 */
    TEST_ASSERT_EQUAL_UINT(1, flood(10));
    pal.now_ms += 2900U;
    TEST_ASSERT_EQUAL_UINT(0, flood(10));       /* 10 short */
    pal.now_ms += 200U;
    TEST_ASSERT_EQUAL_UINT(1, flood(10));
}

/* The default, with messages of 1,000 bytes: 32,768 a second, 60 s of them. */
static void test_large_messages_meet_the_bytes_first(void)
{
    static uint8_t big[974];

    cfg.limit.messages_per_s = IOTC_NO_LIMIT;
    begin();
    msg.payload = big;
    msg.payload_len = sizeof(big);
    TEST_ASSERT_EQUAL_UINT(1967, flood(2100));  /* 1,966,080 bytes, the last over it */
}

static void test_without_a_limit_there_is_none(void)
{
    cfg.limit.messages_per_s = IOTC_NO_LIMIT;
    cfg.limit.bytes_per_s = IOTC_NO_LIMIT;
    begin();
    TEST_ASSERT_EQUAL_UINT(5000, flood(5000));
    TEST_ASSERT_EQUAL_UINT32(0, over_limit());
}

/* Nothing overflows, however large the integrator's numbers are. */
static void test_the_largest_numbers_are_taken_too(void)
{
    cfg.limit.messages_per_s = UINT32_MAX - 1U;
    cfg.limit.bytes_per_s = UINT32_MAX - 1U;
    cfg.limit.reserve_s = UINT32_MAX;
    begin();
    TEST_ASSERT_EQUAL_UINT(1000, flood(1000));
    pal.now_ms += 0x7FFFFFFFU;
    TEST_ASSERT_EQUAL_UINT(1000, flood(1000));
}

/* How long to wait, for a module that publishes much: to the millisecond,
 * whichever limit is the longer one, and a minute at most. */
static void test_the_wait_is_until_there_is_room(void)
{
    static uint8_t big[1974];

    cfg.limit.messages_per_s = 3;
    cfg.limit.bytes_per_s = 1000;
    cfg.limit.reserve_s = 1;
    begin();
    TEST_ASSERT_EQUAL_UINT32(0, iotc_module_limit_wait(&client));
    TEST_ASSERT_EQUAL_UINT(3, flood(10));               /* 3 messages, 108 bytes */
    TEST_ASSERT_EQUAL_UINT32(334, iotc_module_limit_wait(&client));
    pal.now_ms += 333U;
    TEST_ASSERT_EQUAL_UINT(0, flood(1));
    pal.now_ms += 1U;
    TEST_ASSERT_EQUAL_UINT32(0, iotc_module_limit_wait(&client));

    msg.payload = big;
    msg.payload_len = sizeof(big);                      /* 2,000 bytes with the topic */
    pal.now_ms += 1000U;
    TEST_ASSERT_EQUAL_UINT(1, flood(1));                /* 1,000 too many */
    TEST_ASSERT_EQUAL_UINT32(1001, iotc_module_limit_wait(&client));
    pal.now_ms += 1000U;
    TEST_ASSERT_EQUAL_UINT(0, flood(1));
    pal.now_ms += 1U;
    TEST_ASSERT_EQUAL_UINT(1, flood(1));
}

static void test_a_long_wait_is_cut_to_a_minute(void)
{
    static uint8_t big[1974];

    cfg.limit.bytes_per_s = 1;
    cfg.limit.reserve_s = 1;
    begin();
    msg.payload = big;
    msg.payload_len = sizeof(big);
    TEST_ASSERT_EQUAL_UINT(1, flood(1));
    TEST_ASSERT_EQUAL_UINT32(60000, iotc_module_limit_wait(&client));
}

/* --- What counts ------------------------------------------------------------------- */

static void test_a_refused_message_was_never_taken(void)
{
    uint32_t id = 77;
    iotc_stats_t before, after;

    cfg.limit.messages_per_s = 1;
    cfg.limit.reserve_s = 1;
    begin();
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)drain();
    iotc_stats(&client, &before);
    TEST_ASSERT_EQUAL_STRING("IOTC_E_RATE", iotc_status_name(iotc_publish(&client, &msg, &id)));
    TEST_ASSERT_EQUAL_UINT8(1, client.qos1_reserved);       /* the first one's only */
    TEST_ASSERT_EQUAL_UINT32(77, id);
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT(0, count_events(IOTC_EV_PUBLISHED));
    iotc_stats(&client, &after);
    TEST_ASSERT_EQUAL_UINT32(before.not_published, after.not_published);
    TEST_ASSERT_EQUAL_UINT32(before.published, after.published);
    TEST_ASSERT_EQUAL_UINT32(1, after.over_limit);
}

/* One refused for another reason costs nothing: not a full queue, not the
 * gate. */
static void test_only_what_is_taken_counts(void)
{
    begin();
    for (unsigned int i = 0; i < IOTC_COMMAND_QUEUE_LEN; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    }
    for (unsigned int i = 0; i < 1000U; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_E_FULL, iotc_publish(&client, &msg, NULL));
    }
    (void)drain();
    iotc_module_gate(&client, &module, false);
    for (unsigned int i = 0; i < 1000U; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_E_GATED, iotc_publish(&client, &msg, NULL));
    }
    iotc_module_gate(&client, &module, true);
    (void)drain();
    TEST_ASSERT_EQUAL_UINT(RESERVE - IOTC_COMMAND_QUEUE_LEN, flood(700));
}

/* A fault that also breaks the connection gains nothing by it, and a kept
 * message counts once, however often it goes. */
static void test_a_new_connection_brings_no_new_reserve(void)
{
    uint32_t since;

    cfg.clean_session = false;
    begin();
    msg.qos = 1;
    TEST_ASSERT_EQUAL_UINT(1, flood(1));        /* its PUBACK never comes */
    msg.qos = 0;
    TEST_ASSERT_EQUAL_UINT(RESERVE - 1U, flood(700));
    since = pal.now_ms;
    lose();
    reconnect(true);
    TEST_ASSERT_TRUE(pal.now_ms - since < 60000U);
    (void)drain();
    TEST_ASSERT_EQUAL_UINT((pal.now_ms - since) / 100U, flood(700));
}

/* The registration, the configuration and the health report go, whatever
 * the application does, and take nothing from it. */
static void test_the_modules_messages_dont_count(void)
{
    begin();
    for (unsigned int i = 0; i < 100U; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_publish(&client, &module, &msg, NULL));
        (void)drain();
    }
    TEST_ASSERT_EQUAL_UINT(RESERVE, flood(700));
    for (unsigned int i = 0; i < 100U; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_publish(&client, &module, &msg, NULL));
        (void)drain();
    }
}

/* --- What is said of it ------------------------------------------------------------- */

/* One line when it begins and one when it is over, a minute after the last
 * refusal, with how many there were: not one for each. */
static void test_the_log_says_when_it_begins_and_ends(void)
{
    uint32_t next;

    begin();
    TEST_ASSERT_EQUAL_UINT(RESERVE, flood(RESERVE));
    TEST_ASSERT_EQUAL_UINT(0, n_over);
    (void)flood(100);
    TEST_ASSERT_EQUAL_UINT(1, n_over);
    for (unsigned int i = 0; i < 3U; i++) {     /* it comes and goes: still the same */
        pal.now_ms += QUIET_MS - 1U;
        (void)drain();
        (void)flood(700);
    }
    TEST_ASSERT_EQUAL_UINT(1, n_over);
    TEST_ASSERT_EQUAL_UINT(0, n_within);

    next = drain();
    TEST_ASSERT_EQUAL_UINT32(pal.now_ms + QUIET_MS, next);      /* it wakes for the end by itself */
    pal.now_ms = next;
    (void)drain();
    TEST_ASSERT_EQUAL_UINT(1, n_within);
    TEST_ASSERT_EQUAL_UINT32(over_limit(), within_count);

    (void)flood(700);                                           /* another time */
    TEST_ASSERT_EQUAL_UINT(2, n_over);
}

/* Another task's loop mustn't keep the client's from sleeping. */
static void test_only_the_first_refusal_wakes_the_client(void)
{
    unsigned int wakes;

    cfg.limit.messages_per_s = 1;
    cfg.limit.reserve_s = 1;
    begin();
    TEST_ASSERT_EQUAL_UINT(1, flood(1));
    wakes = pal.wakes;
    for (unsigned int i = 0; i < 100U; i++) {
        TEST_ASSERT_EQUAL_STRING("IOTC_E_RATE", iotc_status_name(iotc_publish(&client, &msg, NULL)));
    }
    TEST_ASSERT_EQUAL_UINT(wakes + 1U, pal.wakes);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_reserve_goes_at_once_and_then_so_many_a_second);
    RUN_TEST(test_a_quiet_time_saves_no_more_than_the_reserve);
    RUN_TEST(test_it_holds_over_the_clocks_wrap);
    RUN_TEST(test_the_bytes_have_a_limit_of_their_own);
    RUN_TEST(test_large_messages_meet_the_bytes_first);
    RUN_TEST(test_without_a_limit_there_is_none);
    RUN_TEST(test_the_largest_numbers_are_taken_too);
    RUN_TEST(test_the_wait_is_until_there_is_room);
    RUN_TEST(test_a_long_wait_is_cut_to_a_minute);
    RUN_TEST(test_a_refused_message_was_never_taken);
    RUN_TEST(test_only_what_is_taken_counts);
    RUN_TEST(test_a_new_connection_brings_no_new_reserve);
    RUN_TEST(test_the_modules_messages_dont_count);
    RUN_TEST(test_the_log_says_when_it_begins_and_ends);
    RUN_TEST(test_only_the_first_refusal_wakes_the_client);
    return UNITY_END();
}
