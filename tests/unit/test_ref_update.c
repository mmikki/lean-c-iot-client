/*
 * iotc-ref's side of a signed update (app/linux/ref_update.h): what it asks of
 * iotc-update and when, and what it makes of the answers, whole or not. The
 * test is iotc-update, on a real socket, and the clock is the test's.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "ref_update.h"
#include "unity.h"

#define BOOT "6a1c8a52-6f0e-4b8f-9d5e-0c7a4f0f9a11"
#define LINE(state) state " u-42 1.3.0 B 0 " BOOT
#define DAY_MS 86400000U

static char dir[] = "/tmp/iotc-upd-XXXXXX", path[64];
static int server;
static ref_update_t u;
static uint32_t now, next;
static const char *first_word;   /* the answer to what ref_update_open() asks; NULL: none */

static void listen_again(void)
{
    struct sockaddr_un a;

    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    memcpy(a.sun_path, path, strlen(path));
    server = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    TEST_ASSERT_TRUE(server >= 0);
    TEST_ASSERT_EQUAL_INT(0, bind(server, (const struct sockaddr *)&a, sizeof(a)));
    TEST_ASSERT_EQUAL_INT(0, listen(server, 4));
}

static void stop_listening(void)
{
    (void)close(server);
    (void)unlink(path);
    server = -1;
}

void setUp(void)
{
    (void)snprintf(path, sizeof(path), "%s/s", dir);
    listen_again();
    memset(&u, 0, sizeof(u));
    now = 1000U;
    first_word = NULL;
}

void tearDown(void)
{
    if (u.fd > 0) {
        (void)close(u.fd);
    }
    if (server >= 0) {
        stop_listening();
    }
}

/* The request that waits, answered with len bytes, or closed without a word
 * if reply is NULL. false: none waits. */
static bool answer_bytes(const char *want, const void *reply, size_t len)
{
    char text[UPD_TEXT_MAX + 1U];
    int fd = accept4(server, NULL, NULL, SOCK_CLOEXEC);
    ssize_t n;

    if (fd < 0) {
        TEST_ASSERT_EQUAL_INT(EAGAIN, errno);
        return false;
    }
    n = recv(fd, text, UPD_TEXT_MAX, 0);
    TEST_ASSERT_TRUE(n > 0);
    text[n] = '\0';
    TEST_ASSERT_EQUAL_STRING(want, text);
    if (reply != NULL) {
        TEST_ASSERT_EQUAL_INT((int)len, (int)send(fd, reply, len, MSG_NOSIGNAL));
    }
    (void)close(fd);
    return true;
}

static bool answer(const char *want, const char *reply)
{
    return answer_bytes(want, reply, reply != NULL ? strlen(reply) : 0U);
}

static ref_upd_event_t poll_at(uint32_t at)
{
    now = at;
    next = now + 60000U;
    return ref_update_poll(&u, now, &next);
}

/* Each look at the clock is 20 ms later, and the server's turn. */
static uint32_t clock_and_server(void *ctx)
{
    (void)ctx;
    now += 20U;
    if (first_word != NULL) {
        (void)answer("status", first_word);
    }
    return now;
}

static void open_with(const char *word)
{
    first_word = word;
    ref_update_open(&u, path, clock_and_server, NULL);
}

/* One request and its answer, from an idle or a waiting state. */
static ref_upd_event_t round_trip(const char *want, const char *reply)
{
    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now + 1000U));
    TEST_ASSERT_TRUE_MESSAGE(answer(want, reply), want);
    return poll_at(now + 50U);
}

static void test_without_a_socket_it_does_nothing(void)
{
    ref_update_open(&u, NULL, clock_and_server, NULL);
    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now + 5000U));
    TEST_ASSERT_EQUAL_UINT32(now + 60000U, next);
}

static void test_the_first_word_comes_before_the_registration(void)
{
    open_with(LINE("installed"));
    TEST_ASSERT_EQUAL_INT(UPD_INSTALLED, u.rec.state);
    TEST_ASSERT_EQUAL_STRING("u-42", u.rec.id);
    TEST_ASSERT_EQUAL_STRING("1.3.0", u.rec.version);
    TEST_ASSERT_FALSE(u.watch);

    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now + 5000U));   /* and it is left alone */
    TEST_ASSERT_FALSE(answer("status", NULL));
    TEST_ASSERT_EQUAL_UINT32(now + 60000U, next);
}

static void test_a_start_waits_three_seconds_at_most(void)
{
    uint32_t start = now;

    open_with(NULL);   /* it listens, and never answers */
    TEST_ASSERT_UINT32_WITHIN(60U, start + 3000U, now);
    TEST_ASSERT_EQUAL_INT(UPD_NONE, u.rec.state);

    TEST_ASSERT_TRUE(answer("status", LINE("trial")));   /* it is still asked */
    TEST_ASSERT_EQUAL_INT(REF_UPD_CHANGED, poll_at(now + 50U));
    TEST_ASSERT_EQUAL_INT(UPD_TRIAL, u.rec.state);
}

static void test_no_one_listens_yet(void)
{
    stop_listening();
    open_with(NULL);
    TEST_ASSERT_EQUAL_INT(-1, u.fd);
    listen_again();
    TEST_ASSERT_EQUAL_INT(REF_UPD_CHANGED, round_trip("status", LINE("installed")));
}

static void test_a_path_too_long_is_no_overflow(void)
{
    char longer[200];

    memset(longer, 'x', sizeof(longer) - 1U);
    longer[sizeof(longer) - 1U] = '\0';
    ref_update_open(&u, longer, clock_and_server, NULL);
    TEST_ASSERT_EQUAL_INT(-1, u.fd);
    TEST_ASSERT_EQUAL_INT(UPD_NONE, u.rec.state);
}

static void test_an_order_from_start_to_restart(void)
{
    open_with(LINE("installed"));
    ref_update_install(&u, "u-43", "1.4.0");
    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now));   /* sent at once */
    TEST_ASSERT_EQUAL_UINT32(now + 50U, next);              /* and its answer looked for soon */
    TEST_ASSERT_TRUE(answer("install u-43 1.4.0", "ok"));
    TEST_ASSERT_EQUAL_INT(REF_UPD_TAKEN, poll_at(now + 50U));
    TEST_ASSERT_EQUAL_STRING("", u.order);

    TEST_ASSERT_EQUAL_INT(REF_UPD_CHANGED, round_trip("status", "installing u-43 1.4.0 B 0 " BOOT));
    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, round_trip("status", "installing u-43 1.4.0 B 0 " BOOT));
    TEST_ASSERT_EQUAL_INT(REF_UPD_CHANGED, round_trip("status", "restart u-43 1.4.0 B 0 " BOOT));
    TEST_ASSERT_TRUE(u.watch);
    TEST_ASSERT_EQUAL_INT(REF_UPD_CHANGED, round_trip("status", "refused u-43 1.4.0 B 0 " BOOT));
    TEST_ASSERT_FALSE(u.watch);
}

static void test_the_answers_to_an_order(void)
{
    static const struct { const char *reply; ref_upd_event_t e; } c[] = {
        { "ok", REF_UPD_TAKEN },       { "done", REF_UPD_TAKEN },     { "busy", REF_UPD_NOT_TAKEN },
        { "bad", REF_UPD_NOT_TAKEN },  { "okay", REF_UPD_NOT_TAKEN }, { "o", REF_UPD_NOT_TAKEN },
        { "done ", REF_UPD_NOT_TAKEN }
    };

    for (size_t i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
        open_with(LINE("installed"));
        ref_update_install(&u, "u-43", "1.4.0");
        TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now));
        TEST_ASSERT_TRUE(answer("install u-43 1.4.0", c[i].reply));
        TEST_ASSERT_EQUAL_INT_MESSAGE(c[i].e, poll_at(now + 50U), c[i].reply);
        TEST_ASSERT_EQUAL_STRING("", u.order);
    }
}

static void test_an_order_without_an_answer_is_sent_again(void)
{
    open_with(LINE("installed"));
    ref_update_install(&u, "u-43", "1.4.0");
    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now));
    TEST_ASSERT_TRUE(answer("install u-43 1.4.0", NULL));            /* closed without a word */
    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now + 50U));
    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now + 1000U));    /* sent again, and silence */
    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now + 19999U));
    TEST_ASSERT_TRUE(u.fd >= 0);
    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now + 1U));       /* given up */
    TEST_ASSERT_EQUAL_INT(-1, u.fd);
    TEST_ASSERT_TRUE(answer("install u-43 1.4.0", NULL));            /* the one given up */
    TEST_ASSERT_EQUAL_INT(REF_UPD_TAKEN, round_trip("install u-43 1.4.0", "done"));
}

static void test_an_order_during_another_request_waits_its_turn(void)
{
    open_with(LINE("trial"));
    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now + 1000U));    /* "status" is under way */
    ref_update_install(&u, "u-43", "1.4.0");
    TEST_ASSERT_TRUE(answer("status", LINE("installed")));
    TEST_ASSERT_EQUAL_INT(REF_UPD_CHANGED, poll_at(now + 50U));      /* not taken for the order's answer */
    TEST_ASSERT_EQUAL_INT(REF_UPD_TAKEN, round_trip("install u-43 1.4.0", "ok"));
}

static void test_a_system_that_works_says_so_until_it_counts(void)
{
    open_with(LINE("trial"));
    ref_update_works(&u);
    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, round_trip("works", NULL));   /* not heard: again */
    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, round_trip("works", "ok"));
    ref_update_works(&u);                                                /* said: first what came of it */
    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, round_trip("status", LINE("trial")));
    ref_update_works(&u);                                                /* still on trial: said again */
    TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, round_trip("works", "ok"));
    TEST_ASSERT_EQUAL_INT(REF_UPD_CHANGED, round_trip("status", LINE("installed")));
    TEST_ASSERT_FALSE(u.watch);
}

static void test_a_record_that_is_none_changes_nothing(void)
{
    char big[1024];

    open_with(LINE("trial"));
    memset(big, 'x', sizeof(big));
    for (int i = 0; i < 3; i++) {
        static const char nul[] = "installed\0u-42 1.3.0 B 0 " BOOT;

        TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now + 1000U));
        TEST_ASSERT_TRUE(i == 0   ? answer("status", "installed u-42")
                         : i == 1 ? answer_bytes("status", big, sizeof(big))
                                  : answer_bytes("status", nul, sizeof(nul) - 1U));
        TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now + 50U));
        TEST_ASSERT_EQUAL_INT(UPD_TRIAL, u.rec.state);
        TEST_ASSERT_TRUE(u.watch);   /* asked again */
    }
}

/* The millisecond clock is 32 bits: it goes round in 49.7 days. */
static void test_an_order_after_a_long_quiet_time_goes_out_at_once(void)
{
    static const uint32_t days[] = { 1U, 24U, 25U, 30U, 49U, 60U };

    for (size_t i = 0; i < sizeof(days) / sizeof(days[0]); i++) {
        char what[32];

        (void)snprintf(what, sizeof(what), "after %u days", (unsigned)days[i]);
        open_with(LINE("installed"));
        for (uint32_t d = 0; d < days[i]; d++) {   /* the main loop goes on all the time */
            TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now + DAY_MS));
        }
        ref_update_install(&u, "u-43", "1.4.0");
        TEST_ASSERT_EQUAL_INT(REF_UPD_NOTHING, poll_at(now));
        TEST_ASSERT_TRUE_MESSAGE(answer("install u-43 1.4.0", "ok"), what);
        TEST_ASSERT_EQUAL_INT(REF_UPD_TAKEN, poll_at(now + 50U));
    }
}

int main(void)
{
    int failed;

    if (mkdtemp(dir) == NULL) {
        return 1;
    }
    UNITY_BEGIN();
    RUN_TEST(test_without_a_socket_it_does_nothing);
    RUN_TEST(test_the_first_word_comes_before_the_registration);
    RUN_TEST(test_a_start_waits_three_seconds_at_most);
    RUN_TEST(test_no_one_listens_yet);
    RUN_TEST(test_a_path_too_long_is_no_overflow);
    RUN_TEST(test_an_order_from_start_to_restart);
    RUN_TEST(test_the_answers_to_an_order);
    RUN_TEST(test_an_order_without_an_answer_is_sent_again);
    RUN_TEST(test_an_order_during_another_request_waits_its_turn);
    RUN_TEST(test_a_system_that_works_says_so_until_it_counts);
    RUN_TEST(test_a_record_that_is_none_changes_nothing);
    RUN_TEST(test_an_order_after_a_long_quiet_time_goes_out_at_once);
    failed = UNITY_END();
    (void)rmdir(dir);
    return failed;
}
