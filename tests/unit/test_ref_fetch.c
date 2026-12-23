/*
 * The reference firmware's download (app/ref_fetch.h): its five rules.
 */
#include <string.h>

#include "ref_fetch.h"
#include "unity.h"

#define PIECE 512U
#define ROOM 2000U
#define TOPIC "c2d/SN-0001/fw"

static ref_fetch_t f;
static uint32_t next;

void setUp(void)
{
    ref_fetch_start(&f, TOPIC, "1.3.0", 'B', PIECE, ROOM, 1000);
}

void tearDown(void)
{
}

static ref_fetch_do_t look(uint32_t now)
{
    next = now + 100000U;
    return ref_fetch_look(&f, now, true, &next);
}

static ref_piece_t answer(const char *topic, size_t len)
{
    return ref_fetch_answer(&f, (const uint8_t *)topic, strlen(topic), len);
}

static void test_it_asks_for_one_piece_at_a_time_from_where_it_is(void)
{
    char m[REF_FETCH_MESSAGE_MAX];

    TEST_ASSERT_EQUAL_INT(REF_FETCH_ASK, look(1000));
    TEST_ASSERT_EQUAL_UINT(strlen("{\"version\":\"1.3.0\",\"place\":\"B\",\"at\":0,\"len\":512}"),
                           ref_fetch_message(&f, m, sizeof(m)));
    TEST_ASSERT_EQUAL_STRING("{\"version\":\"1.3.0\",\"place\":\"B\",\"at\":0,\"len\":512}", m);
    TEST_ASSERT_EQUAL_UINT(0, ref_fetch_message(&f, m, 20));
    TEST_ASSERT_EQUAL_INT(REF_FETCH_NOTHING, look(1001));
    TEST_ASSERT_EQUAL_INT(REF_PIECE_NEXT, answer(TOPIC "/1.3.0/B/0", PIECE));
    ref_fetch_taken(&f, PIECE, 1100);
    TEST_ASSERT_EQUAL_INT(REF_FETCH_ASK, look(1100));
    (void)ref_fetch_message(&f, m, sizeof(m));
    TEST_ASSERT_EQUAL_STRING("{\"version\":\"1.3.0\",\"place\":\"B\",\"at\":512,\"len\":512}", m);
}

static void test_only_the_piece_it_waits_for_is_taken(void)
{
    TEST_ASSERT_EQUAL_INT(REF_PIECE_DROPPED, answer(TOPIC "/1.3.0/B/0", PIECE));   /* not asked yet */
    (void)look(1000);
    TEST_ASSERT_EQUAL_INT(REF_PIECE_DROPPED, answer(TOPIC "/1.3.0/B/512", PIECE));
    TEST_ASSERT_EQUAL_INT(REF_PIECE_DROPPED, answer(TOPIC "/1.3.0/A/0", PIECE));
    TEST_ASSERT_EQUAL_INT(REF_PIECE_DROPPED, answer(TOPIC "/1.3.1/B/0", PIECE));
    TEST_ASSERT_EQUAL_INT(REF_PIECE_DROPPED, answer(TOPIC "/1.3.0/B/00", PIECE));
    TEST_ASSERT_EQUAL_INT(REF_PIECE_DROPPED, answer(TOPIC "/1.3.0/B/", PIECE));
    TEST_ASSERT_EQUAL_INT(REF_PIECE_DROPPED, answer(TOPIC "/1.3.0/B/0", PIECE + 1U));
    TEST_ASSERT_EQUAL_INT(REF_PIECE_NEXT, answer(TOPIC "/1.3.0/B/0", PIECE));
    ref_fetch_taken(&f, PIECE, 1100);
    TEST_ASSERT_EQUAL_INT(REF_PIECE_DROPPED, answer(TOPIC "/1.3.0/B/512", PIECE));  /* not asked yet */
    (void)look(1100);
    TEST_ASSERT_EQUAL_INT(REF_PIECE_DROPPED, answer(TOPIC "/1.3.0/B/0", PIECE));    /* the same again */
}

static void test_a_topic_too_long_to_check_is_dropped(void)
{
    char serial[REF_FETCH_TOPIC_MAX + 1U];

    memset(serial, 's', sizeof(serial) - 1U);
    serial[sizeof(serial) - 1U] = '\0';
    ref_fetch_start(&f, serial, "1.3.0", 'B', PIECE, ROOM, 1000);
    (void)look(1000);
    TEST_ASSERT_EQUAL_INT(REF_PIECE_DROPPED, answer(serial, PIECE));
}

static void test_without_an_answer_it_asks_ever_more_seldom(void)
{
    static const uint32_t waits[] = { 5000, 10000, 20000, 40000, 60000, 60000 };
    uint32_t now = 1000;

    TEST_ASSERT_EQUAL_INT(REF_FETCH_ASK, look(now));
    for (size_t i = 0; i < sizeof(waits) / sizeof(waits[0]); i++) {
        TEST_ASSERT_EQUAL_INT(REF_FETCH_NOTHING, look(now + waits[i] - 1U));
        TEST_ASSERT_EQUAL_UINT32(now + waits[i], next);
        now += waits[i];
        TEST_ASSERT_EQUAL_INT(REF_FETCH_ASK, look(now));
    }
    TEST_ASSERT_EQUAL_INT(REF_PIECE_NEXT, answer(TOPIC "/1.3.0/B/0", PIECE));
    ref_fetch_taken(&f, PIECE, now);
    TEST_ASSERT_EQUAL_INT(REF_FETCH_ASK, look(now));
    TEST_ASSERT_EQUAL_UINT32(now + 5000U, next);   /* patient no longer */
}

static void test_a_quick_answer_waits_for_the_gap(void)
{
    f.gap_ms = 20;
    (void)look(1000);
    ref_fetch_taken(&f, PIECE, 1005);
    TEST_ASSERT_EQUAL_INT(REF_FETCH_NOTHING, look(1005));
    TEST_ASSERT_EQUAL_UINT32(1020, next);
    TEST_ASSERT_EQUAL_INT(REF_FETCH_ASK, look(1020));
    ref_fetch_taken(&f, PIECE, 1060);
    TEST_ASSERT_EQUAL_INT(REF_FETCH_ASK, look(1060));   /* a slow one doesn't */
}

static void test_a_new_connection_asks_again_at_once(void)
{
    (void)look(1000);
    TEST_ASSERT_EQUAL_INT(REF_FETCH_NOTHING, ref_fetch_look(&f, 1500, false, &next));
    TEST_ASSERT_EQUAL_INT(REF_PIECE_DROPPED, answer(TOPIC "/1.3.0/B/0", PIECE));
    TEST_ASSERT_EQUAL_INT(REF_FETCH_ASK, look(1600));
}

static void test_a_short_piece_is_the_last(void)
{
    (void)look(1000);
    TEST_ASSERT_EQUAL_INT(REF_PIECE_LAST, answer(TOPIC "/1.3.0/B/0", 100));
    ref_fetch_taken(&f, 100, 1100);
    TEST_ASSERT_EQUAL_UINT32(100, f.at);
    TEST_ASSERT_FALSE(f.active);
    TEST_ASSERT_EQUAL_INT(REF_FETCH_NOTHING, look(1100));
    TEST_ASSERT_EQUAL_INT(REF_PIECE_DROPPED, answer(TOPIC "/1.3.0/B/100", 100));
}

static void test_a_file_of_whole_pieces_ends_with_an_empty_one(void)
{
    (void)look(1000);
    ref_fetch_taken(&f, PIECE, 1100);
    (void)look(1100);
    TEST_ASSERT_EQUAL_INT(REF_PIECE_LAST, answer(TOPIC "/1.3.0/B/512", 0));
}

static void test_an_empty_piece_at_the_start_is_no_file(void)
{
    (void)look(1000);
    TEST_ASSERT_EQUAL_INT(REF_PIECE_NO_FILE, answer(TOPIC "/1.3.0/B/0", 0));
}

static void test_more_than_there_is_room_for_is_refused(void)
{
    for (uint32_t i = 0; i < 3U; i++) {
        (void)look(1000);
        ref_fetch_taken(&f, PIECE, 1000);
    }
    (void)look(1000);
    TEST_ASSERT_EQUAL_INT(REF_PIECE_NO_ROOM, answer(TOPIC "/1.3.0/B/1536", ROOM - 1536U + 1U));
    TEST_ASSERT_EQUAL_INT(REF_PIECE_LAST, answer(TOPIC "/1.3.0/B/1536", ROOM - 1536U));
}

static void test_it_gives_up_after_an_hour_connected_or_not(void)
{
    const uint32_t start = UINT32_MAX - 1000U;   /* and over the clock's wrap */

    for (int may = 0; may < 2; may++) {
        ref_fetch_start(&f, TOPIC, "1.3.0", 'B', PIECE, ROOM, start);
        (void)ref_fetch_look(&f, start + REF_FETCH_LIMIT_MS - 1U, may != 0, &next);
        TEST_ASSERT_TRUE(f.active);
        TEST_ASSERT_EQUAL_INT(REF_FETCH_GIVE_UP, ref_fetch_look(&f, start + REF_FETCH_LIMIT_MS, may != 0, &next));
        TEST_ASSERT_EQUAL_INT(REF_FETCH_NOTHING, ref_fetch_look(&f, start + REF_FETCH_LIMIT_MS, may != 0, &next));
    }
}

static void test_a_version_is_what_a_header_can_hold(void)
{
    static const char *const good[] = { "0.0.0", "1.3.0", "10.20.300", "255.255.65535" };
    static const char *const bad[] = { "", "1", "1.3", "1.3.", "1.3.0.1", ".3.0", "1..0", "01.3.0", "1.03.0", "1.3.00",
                                       "256.0.0", "0.256.0", "0.0.65536", "99999999999.0.0", "1.3.0-rc1", "1.3.0 ",
                                       "+1.3.0", "-1.3.0", "a.b.c", "1.3/0" };

    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        TEST_ASSERT_TRUE_MESSAGE(ref_fetch_version_ok(good[i]), good[i]);
    }
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_FALSE_MESSAGE(ref_fetch_version_ok(bad[i]), bad[i]);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_it_asks_for_one_piece_at_a_time_from_where_it_is);
    RUN_TEST(test_only_the_piece_it_waits_for_is_taken);
    RUN_TEST(test_a_topic_too_long_to_check_is_dropped);
    RUN_TEST(test_without_an_answer_it_asks_ever_more_seldom);
    RUN_TEST(test_a_quick_answer_waits_for_the_gap);
    RUN_TEST(test_a_new_connection_asks_again_at_once);
    RUN_TEST(test_a_short_piece_is_the_last);
    RUN_TEST(test_a_file_of_whole_pieces_ends_with_an_empty_one);
    RUN_TEST(test_an_empty_piece_at_the_start_is_no_file);
    RUN_TEST(test_more_than_there_is_room_for_is_refused);
    RUN_TEST(test_it_gives_up_after_an_hour_connected_or_not);
    RUN_TEST(test_a_version_is_what_a_header_can_hold);
    return UNITY_END();
}
