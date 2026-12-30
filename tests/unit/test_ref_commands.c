/*
 * The reference applications' commands (app/ref_commands.h): ping with
 * its ID and uptime, the LED, a refusal of any other, and of what can't be read;
 * the longest reply fits; the uptime across the clock's wrap. And each command that
 * changes something is done once, by its ID, and not too often (CMD-2, CMD-3).
 */
#include <stdio.h>
#include <string.h>

#include "ref_commands.h"
#include "unity.h"

static char reply[REF_REPLY_MAX];
static size_t reply_len;

static const ref_io_t *io;   /* what the device has: NULL, nothing */
static bool led_works;
static int led_is;           /* -1: never set */
static unsigned led_set;     /* how many times */
static ref_commands_t commands;

static bool led(void *ctx, bool on)
{
    (void)ctx;
    led_set++;
    if (led_works) {
        led_is = on ? 1 : 0;
    }
    return led_works;
}

static const ref_io_t with_led = { NULL, NULL, NULL, led, NULL };

void setUp(void)
{
    memset(reply, 0, sizeof(reply));
    reply_len = 0;
    io = NULL;
    led_works = true;
    led_is = -1;
    led_set = 0;
    ref_commands_start(&commands, 0);
}

void tearDown(void)
{
}

/* A command that may have no reply: then reply is "". */
static ref_cmd_t send(const char *cmd, uint32_t uptime_s)
{
    ref_cmd_t c = ref_command(&commands, (const uint8_t *)cmd, strlen(cmd), false, uptime_s, io, reply,
                              sizeof(reply), &reply_len);

    reply[reply_len < sizeof(reply) ? reply_len : sizeof(reply) - 1U] = '\0';
    return c;
}

static ref_cmd_t run(const char *cmd, uint32_t uptime_s)
{
    ref_cmd_t c = send(cmd, uptime_s);

    TEST_ASSERT_NOT_EQUAL_size_t(0, reply_len);
    return c;
}

/* {"do":"led","id":id,"on":on}, with a new ID each time it is asked for. */
static const char *led_command(unsigned id, bool on)
{
    static char cmd[64];

    (void)snprintf(cmd, sizeof(cmd), "{\"do\":\"led\",\"id\":%u,\"on\":%s}", id, on ? "true" : "false");
    return cmd;
}

static void test_ping_is_answered_with_its_id_and_the_uptime(void)
{
    TEST_ASSERT_EQUAL_INT(REF_CMD_PING, run("{\"do\":\"ping\",\"id\":7}", 123));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"ping\",\"id\":7,\"uptime_s\":123}", reply);
    TEST_ASSERT_EQUAL_INT(REF_CMD_PING, run("{\"id\":\"a-1:b_2.c\",\"do\":\"ping\",\"more\":[1]}", 0));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"ping\",\"id\":\"a-1:b_2.c\",\"uptime_s\":0}", reply);
}

/* Without one, nobody could tell a repeat. */
static void test_a_command_without_an_id_is_malformed(void)
{
    io = &with_led;
    TEST_ASSERT_EQUAL_INT(REF_CMD_MALFORMED, run("{\"do\":\"ping\"}", 1));
    TEST_ASSERT_EQUAL_INT(REF_CMD_MALFORMED, run("{\"do\":\"led\",\"on\":true}", 1));
    TEST_ASSERT_EQUAL_STRING("{\"error\":\"malformed\"}", reply);
    TEST_ASSERT_EQUAL_INT(-1, led_is);
}

static void test_a_command_it_does_not_know_is_refused(void)
{
    TEST_ASSERT_EQUAL_INT(REF_CMD_UNKNOWN, run("{\"do\":\"reboot\",\"id\":\"x\"}", 5));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"reboot\",\"id\":\"x\",\"error\":\"unknown\"}", reply);
    TEST_ASSERT_EQUAL_INT(REF_CMD_UNKNOWN, run("{\"do\":\"pin\",\"id\":1}", 5));
    TEST_ASSERT_EQUAL_INT(REF_CMD_UNKNOWN, run("{\"do\":\"pings\",\"id\":1}", 5));
}

static void test_the_led_is_set_and_then_answered(void)
{
    io = &with_led;
    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, run("{\"do\":\"led\",\"id\":8,\"on\":true}", 5));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"led\",\"id\":8,\"on\":true}", reply);
    TEST_ASSERT_EQUAL_INT(1, led_is);
    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, run("{\"do\":\"led\",\"id\":\"x\",\"on\":false}", 5));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"led\",\"id\":\"x\",\"on\":false}", reply);
    TEST_ASSERT_EQUAL_INT(0, led_is);
    led_works = false;
    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, run("{\"do\":\"led\",\"id\":9,\"on\":true}", 5));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"led\",\"id\":9,\"error\":\"failed\"}", reply);
}

static void test_a_malformed_led_command_does_nothing(void)
{
    static const char *const bad[] = {
        "{\"do\":\"led\",\"id\":1}",
        "{\"do\":\"led\",\"id\":1,\"on\":1}",
        "{\"do\":\"led\",\"id\":1,\"on\":\"true\"}",
        "{\"do\":\"led\",\"id\":1,\"on\":null}",
        "{\"do\":\"led\",\"id\":\"has space\",\"on\":true}",
    };

    io = &with_led;
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(REF_CMD_MALFORMED, run(bad[i], (uint32_t)i), bad[i]);
        TEST_ASSERT_EQUAL_STRING_MESSAGE("{\"error\":\"malformed\"}", reply, bad[i]);
    }
    TEST_ASSERT_EQUAL_INT(-1, led_is);
}

static void test_a_device_without_an_led_does_not_know_the_command(void)
{
    static const ref_io_t none = { NULL, NULL, NULL, NULL, NULL };

    TEST_ASSERT_EQUAL_INT(REF_CMD_UNKNOWN, run(led_command(1, true), 5));
    io = &none;
    TEST_ASSERT_EQUAL_INT(REF_CMD_UNKNOWN, run(led_command(1, true), 5));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"led\",\"id\":1,\"error\":\"unknown\"}", reply);
}

/* Nothing the device can't vouch for is repeated in its reply. */
static void test_what_it_cannot_read_is_refused_without_repeating_it(void)
{
    static const char *const bad[] = {
        "",
        "not json",
        "[\"ping\"]",
        "{}",
        "{\"do\":1,\"id\":1}",
        "{\"do\":\"\",\"id\":1}",
        "{\"do\":\"p i n g\",\"id\":1}",
        "{\"do\":\"pi\\\"ng\",\"id\":1}",
        "{\"do\":\"ping\",\"id\":\"\"}",
        "{\"do\":\"ping\",\"id\":\"has space\"}",
        "{\"do\":\"ping\",\"id\":-1}",
        "{\"do\":\"ping\",\"id\":1.5}",
        "{\"do\":\"ping\",\"id\":4294967296}",
        "{\"do\":\"ping\",\"id\":true}",
        "{\"do\":\"ping\",\"id\":{}}",
        "{\"do\":\"ping\",\"id\":\"123456789012345678901234567890123\"}",
        "{\"do\":\"123456789012345678901234567890123\",\"id\":1}",
        "{\"do\":\"ping\"",
    };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(REF_CMD_MALFORMED, run(bad[i], (uint32_t)i), bad[i]);
        TEST_ASSERT_EQUAL_STRING_MESSAGE("{\"error\":\"malformed\"}", reply, bad[i]);
    }
}

static void test_the_longest_reply_fits(void)
{
    const char *cmd = "{\"do\":\"abcdefghijklmnopqrstuvwxyz012345\",\"id\":\"abcdefghijklmnopqrstuvwxyz012345\"}";

    TEST_ASSERT_EQUAL_INT(REF_CMD_UNKNOWN, run(cmd, 1));
    TEST_ASSERT_LESS_OR_EQUAL_size_t(REF_REPLY_MAX, reply_len);
    TEST_ASSERT_EQUAL_INT(REF_CMD_PING, run("{\"do\":\"ping\",\"id\":\"abcdefghijklmnopqrstuvwxyz012345\"}",
                                            4294967295U));
}

static void test_more_room_than_a_reply_needs_changes_nothing(void)
{
    static const char on[] = "{\"do\":\"led\",\"id\":1,\"on\":true}";
    char large[2U * REF_REPLY_MAX];
    size_t len = 0;

    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, ref_command(&commands, (const uint8_t *)on, strlen(on), false, 1, &with_led,
                                                   large, sizeof(large), &len));
    TEST_ASSERT_EQUAL_size_t(strlen(on), len);
    TEST_ASSERT_EQUAL_MEMORY(on, large, len);
}

static void test_a_reply_that_does_not_fit_is_none(void)
{
    static const char on[] = "{\"do\":\"led\",\"id\":1,\"on\":true}";
    char small[8];
    size_t len = 99;

    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, ref_command(&commands, (const uint8_t *)on, strlen(on), false, 1, &with_led,
                                                   small, sizeof(small), &len));
    TEST_ASSERT_EQUAL_size_t(0, len);
    io = &with_led;
    TEST_ASSERT_EQUAL_INT(REF_CMD_AGAIN, send(on, 2));   /* done, and still known */
    TEST_ASSERT_EQUAL_UINT(1, led_set);
    TEST_ASSERT_EQUAL_size_t(0, reply_len);

    (void)run(led_command(2, true), 3);                  /* and the other way round */
    TEST_ASSERT_EQUAL_INT(REF_CMD_AGAIN, ref_command(&commands, (const uint8_t *)led_command(2, true),
                                                     strlen(led_command(2, true)), false, 4, &with_led, small,
                                                     sizeof(small), &len));
    TEST_ASSERT_EQUAL_size_t(0, len);
}

/* --- Done once (CMD-2) ------------------------------------------------------------ */

static void test_a_command_that_comes_again_gets_the_same_reply_and_is_not_done(void)
{
    static const char on[] = "{\"do\":\"led\",\"id\":\"c-9\",\"on\":true}";

    io = &with_led;
    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, run(on, 5));
    TEST_ASSERT_EQUAL_INT(REF_CMD_AGAIN, run(on, 6));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"led\",\"id\":\"c-9\",\"on\":true}", reply);
    TEST_ASSERT_EQUAL_UINT(1, led_set);
}

static void test_a_late_repeat_does_not_undo_what_came_after_it(void)
{
    io = &with_led;
    (void)run(led_command(1, true), 5);
    (void)run(led_command(2, false), 6);
    TEST_ASSERT_EQUAL_INT(REF_CMD_AGAIN, run(led_command(1, true), 15));
    TEST_ASSERT_EQUAL_INT(0, led_is);
}

static void test_a_command_that_failed_is_not_tried_again_by_a_repeat(void)
{
    io = &with_led;
    led_works = false;
    (void)run(led_command(1, true), 5);
    led_works = true;
    TEST_ASSERT_EQUAL_INT(REF_CMD_AGAIN, run(led_command(1, true), 6));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"led\",\"id\":1,\"error\":\"failed\"}", reply);
    TEST_ASSERT_EQUAL_INT(-1, led_is);
}

static void test_an_id_with_another_content_is_refused(void)
{
    io = &with_led;
    (void)run("{\"do\":\"led\",\"id\":7,\"on\":true}", 5);
    TEST_ASSERT_EQUAL_INT(REF_CMD_ID_USED, run("{\"do\":\"led\",\"id\":7,\"on\":true,\"for_s\":60}", 6));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"led\",\"id\":7,\"error\":\"id_used\"}", reply);
    TEST_ASSERT_EQUAL_UINT(1, led_set);
    /* 7 and "7" are two IDs. */
    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, run("{\"do\":\"led\",\"id\":\"7\",\"on\":true}", 7));
}

static void test_the_last_ones_are_known_and_a_flood_of_pings_does_not_push_them_out(void)
{
    io = &with_led;
    for (unsigned id = 0; id < REF_DONE_MAX; id++) {
        TEST_ASSERT_EQUAL_INT(REF_CMD_LED, run(led_command(id, true), id));
    }
    for (uint32_t s = 10; s < 100; s++) {
        TEST_ASSERT_EQUAL_INT(REF_CMD_PING, run("{\"do\":\"ping\",\"id\":0}", s));
    }
    for (unsigned id = 0; id < REF_DONE_MAX; id++) {
        TEST_ASSERT_EQUAL_INT(REF_CMD_AGAIN, run(led_command(id, true), 200U + id));
    }
    TEST_ASSERT_EQUAL_UINT(REF_DONE_MAX, led_set);
    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, run(led_command(REF_DONE_MAX, true), 300));
    TEST_ASSERT_EQUAL_INT(REF_CMD_AGAIN, run(led_command(1, true), 301));
    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, run(led_command(0, true), 302));   /* the oldest is forgotten */
}

static void test_a_retained_command_is_never_done_and_has_no_reply(void)
{
    static const char on[] = "{\"do\":\"led\",\"id\":1,\"on\":true}";

    TEST_ASSERT_EQUAL_INT(REF_CMD_RETAINED, ref_command(&commands, (const uint8_t *)on, strlen(on), true, 1, &with_led,
                                                        reply, sizeof(reply), &reply_len));
    TEST_ASSERT_EQUAL_size_t(0, reply_len);
    TEST_ASSERT_EQUAL_INT(-1, led_is);
}

/* --- Not too often (CMD-3) ------------------------------------------------------------ */

static void test_a_flood_with_new_ids_is_refused_and_only_its_first_refusal_is_said(void)
{
    unsigned pings = 0, refusals = 0;

    for (unsigned id = 0; id < 1000; id++) {
        char cmd[48];
        ref_cmd_t c;

        (void)snprintf(cmd, sizeof(cmd), "{\"do\":\"ping\",\"id\":%u}", id);
        c = send(cmd, 5);
        TEST_ASSERT_TRUE(c == REF_CMD_PING || c == REF_CMD_TOO_OFTEN);
        if (c == REF_CMD_PING) {
            TEST_ASSERT_NOT_EQUAL_size_t(0, reply_len);
            pings++;
        } else if (reply_len != 0U) {
            TEST_ASSERT_EQUAL_STRING("{\"do\":\"ping\",\"id\":6,\"error\":\"too_often\"}", reply);
            refusals++;
        }
    }
    TEST_ASSERT_EQUAL_UINT(6, pings);
    TEST_ASSERT_EQUAL_UINT(1, refusals);
    TEST_ASSERT_EQUAL_INT(REF_CMD_PING, run("{\"do\":\"ping\",\"id\":1}", 6));   /* one a second */
    TEST_ASSERT_EQUAL_INT(REF_CMD_TOO_OFTEN, run("{\"do\":\"ping\",\"id\":2}", 6));
    TEST_ASSERT_EQUAL_INT(REF_CMD_TOO_OFTEN, send("{\"do\":\"ping\",\"id\":3}", 6));
    TEST_ASSERT_EQUAL_size_t(0, reply_len);
}

static void test_what_cannot_be_read_uses_the_replies_too(void)
{
    for (int i = 0; i < 6; i++) {
        TEST_ASSERT_EQUAL_INT(REF_CMD_MALFORMED, run("x", 5));
    }
    TEST_ASSERT_EQUAL_INT(REF_CMD_TOO_OFTEN, send("x", 5));
    TEST_ASSERT_EQUAL_size_t(0, reply_len);
}

static void test_the_led_is_switched_on_only_so_often(void)
{
    unsigned id = 0;

    io = &with_led;
    for (uint32_t s = 0; s < 600; s++) {   /* one a second, each with a new ID */
        ref_cmd_t c = run(led_command(id++, true), s);

        TEST_ASSERT_TRUE(c == REF_CMD_LED || c == REF_CMD_TOO_OFTEN);
    }
    /* 10 at once, and one each 6 s of the 599. */
    TEST_ASSERT_EQUAL_UINT(10U + 599U / 6U, led_set);
}

/* The way to the safe state: in a flood, with an ID used before, and with
 * nothing left to answer with. */
static void test_off_is_always_obeyed(void)
{
    io = &with_led;
    (void)run(led_command(1, true), 5);
    for (unsigned i = 0; i < 100; i++) {
        (void)send("{\"do\":\"ping\",\"id\":1}", 5);
    }
    TEST_ASSERT_EQUAL_INT(REF_CMD_TOO_OFTEN, send(led_command(2, true), 5));
    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, send(led_command(1, false), 5));
    TEST_ASSERT_EQUAL_size_t(0, reply_len);   /* no reply: the cloud asks again */
    TEST_ASSERT_EQUAL_INT(0, led_is);
    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, run(led_command(1, false), 20));
    TEST_ASSERT_EQUAL_STRING("{\"do\":\"led\",\"id\":1,\"on\":false}", reply);
}

/* A slow link: the server hasn't acknowledged the last replies. What can't be answered
 * isn't done, and uses nothing up. */
static void test_while_too_many_replies_wait_only_off_is_obeyed(void)
{
    io = &with_led;
    commands.waiting = REF_REPLIES_WAITING - 1U;
    TEST_ASSERT_EQUAL_INT(REF_CMD_PING, run("{\"do\":\"ping\",\"id\":1}", 5));
    commands.waiting = REF_REPLIES_WAITING;
    for (unsigned id = 2; id < 20U; id++) {
        TEST_ASSERT_EQUAL_INT(REF_CMD_TOO_OFTEN, send(led_command(id, true), 5));
        TEST_ASSERT_EQUAL_size_t(0, reply_len);
        TEST_ASSERT_EQUAL_INT(REF_CMD_TOO_OFTEN, send("x", 5));
        TEST_ASSERT_EQUAL_size_t(0, reply_len);
    }
    TEST_ASSERT_EQUAL_UINT(0, led_set);
    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, send(led_command(20, false), 5));
    TEST_ASSERT_EQUAL_size_t(0, reply_len);
    TEST_ASSERT_EQUAL_INT(0, led_is);

    commands.waiting = 0;   /* acknowledged: the same command, sent again, is done now */
    TEST_ASSERT_EQUAL_INT(REF_CMD_LED, run(led_command(2, true), 5));
    for (int i = 0; i < 4; i++) {   /* the last of the 6 at once */
        TEST_ASSERT_EQUAL_INT(REF_CMD_PING, run("{\"do\":\"ping\",\"id\":1}", 5));
    }
    TEST_ASSERT_EQUAL_INT(REF_CMD_TOO_OFTEN, run("{\"do\":\"ping\",\"id\":1}", 5));   /* the first that is said */
}

static void test_the_names_in_the_log(void)
{
    TEST_ASSERT_EQUAL_STRING("ping", ref_command_name(REF_CMD_PING));
    TEST_ASSERT_EQUAL_STRING("led", ref_command_name(REF_CMD_LED));
    TEST_ASSERT_EQUAL_STRING("unknown", ref_command_name(REF_CMD_UNKNOWN));
    TEST_ASSERT_EQUAL_STRING("malformed", ref_command_name(REF_CMD_MALFORMED));
    TEST_ASSERT_EQUAL_STRING("again", ref_command_name(REF_CMD_AGAIN));
    TEST_ASSERT_EQUAL_STRING("id_used", ref_command_name(REF_CMD_ID_USED));
    TEST_ASSERT_EQUAL_STRING("too_often", ref_command_name(REF_CMD_TOO_OFTEN));
    TEST_ASSERT_EQUAL_STRING("retained", ref_command_name(REF_CMD_RETAINED));
}

static void test_what_is_done_every_so_often_is_due_however_long_it_was_off(void)
{
    static const uint32_t days[] = { 0U, 1U, 24U, 25U, 30U, 49U, 60U };

    for (size_t i = 0; i < sizeof(days) / sizeof(days[0]); i++) {
        uint32_t now = 5000U;
        ref_timer_t t = { now, 0 };

        TEST_ASSERT_TRUE(ref_due(&t, now, 1000U, true));
        TEST_ASSERT_FALSE(ref_due(&t, now + 999U, 1000U, true));
        TEST_ASSERT_TRUE(ref_due(&t, now + 1000U, 1000U, true));
        now += 1000U;
        for (uint32_t d = 0; d < days[i]; d++) {
            now += 86400000U;
            TEST_ASSERT_FALSE(ref_due(&t, now, 1000U, false));
        }
        now += 1000U;
        TEST_ASSERT_TRUE_MESSAGE(ref_due(&t, now, 1000U, true), "on again");
        TEST_ASSERT_EQUAL_UINT32(now + 1000U, t.at);
    }
}

/* An hour, then 5 s: due 5 s after the last time, or at once if that has
 * passed, and once however often the interval changes. */
static void test_a_new_interval_counts_from_the_last_time(void)
{
    const uint32_t hour = 3600000U;
    uint32_t now = UINT32_MAX - 2000U;   /* and across the clock's wrap */
    ref_timer_t t = { now, 0 };

    TEST_ASSERT_TRUE(ref_due(&t, now, hour, true));
    ref_every(&t, 5000U);
    TEST_ASSERT_EQUAL_UINT32(now + 5000U, t.at);
    TEST_ASSERT_FALSE(ref_due(&t, now + 4999U, 5000U, true));
    TEST_ASSERT_TRUE(ref_due(&t, now + 5000U, 5000U, true));
    now += 5000U;
    TEST_ASSERT_FALSE(ref_due(&t, now + 100U, hour, true));   /* a longer one: later */
    TEST_ASSERT_EQUAL_UINT32(now + hour, t.at);
    now += 60000U;
    TEST_ASSERT_TRUE(ref_due(&t, now, 5000U, true));          /* 5 s have long passed */
    for (uint32_t i = 1; i <= 10U; i++) {
        TEST_ASSERT_FALSE(ref_due(&t, now + i, 5000U + i, true));
    }
    TEST_ASSERT_FALSE(ref_due(&t, now + 1000U, 0, false));    /* off, then on with another */
    TEST_ASSERT_FALSE(ref_due(&t, now + 1999U, 2000U, true));
    TEST_ASSERT_TRUE(ref_due(&t, now + 2000U, 2000U, true));
}

static void test_the_uptime_counts_on_across_the_clocks_wrap(void)
{
    ref_uptime_t u;

    ref_uptime_start(&u, 4294966000U);   /* 1,296 ms before the wrap */
    TEST_ASSERT_EQUAL_UINT32(0, ref_uptime_s(&u, 4294966999U));
    TEST_ASSERT_EQUAL_UINT32(1, ref_uptime_s(&u, 4294967295U));
    TEST_ASSERT_EQUAL_UINT32(3, ref_uptime_s(&u, 2000U));   /* 3,296 ms in all */
    TEST_ASSERT_EQUAL_UINT32(3, ref_uptime_s(&u, 2000U));
    TEST_ASSERT_EQUAL_UINT32(3, ref_uptime_s(&u, 2703U));   /* 3,999 */
    TEST_ASSERT_EQUAL_UINT32(4, ref_uptime_s(&u, 2704U));
}

static void test_an_older_time_is_no_jump_of_the_uptime(void)
{
    ref_uptime_t u;

    ref_uptime_start(&u, 1000);
    TEST_ASSERT_EQUAL_UINT32(5, ref_uptime_s(&u, 6000));
    TEST_ASSERT_EQUAL_UINT32(5, ref_uptime_s(&u, 5999));   /* read before that call */
    TEST_ASSERT_EQUAL_UINT32(5, ref_uptime_s(&u, 6999));
    TEST_ASSERT_EQUAL_UINT32(6, ref_uptime_s(&u, 7000));   /* and none was counted twice */
    TEST_ASSERT_EQUAL_UINT32(6U + 2147483U, ref_uptime_s(&u, 7000U + 2147483000U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ping_is_answered_with_its_id_and_the_uptime);
    RUN_TEST(test_a_command_without_an_id_is_malformed);
    RUN_TEST(test_a_command_it_does_not_know_is_refused);
    RUN_TEST(test_the_led_is_set_and_then_answered);
    RUN_TEST(test_a_malformed_led_command_does_nothing);
    RUN_TEST(test_a_device_without_an_led_does_not_know_the_command);
    RUN_TEST(test_what_it_cannot_read_is_refused_without_repeating_it);
    RUN_TEST(test_the_longest_reply_fits);
    RUN_TEST(test_more_room_than_a_reply_needs_changes_nothing);
    RUN_TEST(test_a_reply_that_does_not_fit_is_none);
    RUN_TEST(test_a_command_that_comes_again_gets_the_same_reply_and_is_not_done);
    RUN_TEST(test_a_late_repeat_does_not_undo_what_came_after_it);
    RUN_TEST(test_a_command_that_failed_is_not_tried_again_by_a_repeat);
    RUN_TEST(test_an_id_with_another_content_is_refused);
    RUN_TEST(test_the_last_ones_are_known_and_a_flood_of_pings_does_not_push_them_out);
    RUN_TEST(test_a_retained_command_is_never_done_and_has_no_reply);
    RUN_TEST(test_a_flood_with_new_ids_is_refused_and_only_its_first_refusal_is_said);
    RUN_TEST(test_what_cannot_be_read_uses_the_replies_too);
    RUN_TEST(test_the_led_is_switched_on_only_so_often);
    RUN_TEST(test_off_is_always_obeyed);
    RUN_TEST(test_while_too_many_replies_wait_only_off_is_obeyed);
    RUN_TEST(test_the_names_in_the_log);
    RUN_TEST(test_what_is_done_every_so_often_is_due_however_long_it_was_off);
    RUN_TEST(test_a_new_interval_counts_from_the_last_time);
    RUN_TEST(test_the_uptime_counts_on_across_the_clocks_wrap);
    RUN_TEST(test_an_older_time_is_no_jump_of_the_uptime);
    return UNITY_END();
}
