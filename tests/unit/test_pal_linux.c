/*
 * The Linux PAL (pal/linux) on the host, over loopback: the socket, the
 * wait and the wake, name resolution, the token's library and the log.
 * The system tests (tests/system) use it with the whole client.
 */
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "iotc/iotc_json.h"
#include "iotc_log_ids.h"
#include "iotc_pal_linux.h"
#include "unity.h"

static iotc_pal_t pal;
static int log_pipe[2];
static int listener = -1;
static uint16_t port;

void setUp(void)
{
    iotc_pal_linux_config_t pc;

    memset(&pc, 0, sizeof(pc));
    TEST_ASSERT_EQUAL_INT(0, pipe2(log_pipe, O_NONBLOCK));
    pc.log_fd = log_pipe[1];
    pc.model = "SX100";
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_pal_linux_init(&pal, &pc));
}

void tearDown(void)
{
    iotc_pal_linux_free(&pal);
    (void)close(log_pipe[0]);
    (void)close(log_pipe[1]);
    if (listener >= 0) {
        (void)close(listener);
        listener = -1;
    }
}

/* A server socket on 127.0.0.1, at a port the system chooses. */
static void listen_on_loopback(void)
{
    struct sockaddr_in a;
    socklen_t len = sizeof(a);

    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    listener = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_TRUE(listener >= 0);
    if (listener < 0) {
        return;
    }
    TEST_ASSERT_EQUAL_INT(0, bind(listener, (struct sockaddr *)&a, sizeof(a)));
    TEST_ASSERT_EQUAL_INT(0, listen(listener, 1));
    TEST_ASSERT_EQUAL_INT(0, getsockname(listener, (struct sockaddr *)&a, &len));
    port = ntohs(a.sin_port);
}

static iotc_addr_t loopback(void)
{
    iotc_addr_t a = { 4, { 127, 0, 0, 1 } };

    return a;
}

/* Connect, waiting as the loop would; returns the server's end. */
static int connect_to_listener(void)
{
    iotc_addr_t a = loopback();
    int r = IOTC_PAL_PENDING;

    TEST_ASSERT_EQUAL_INT(0, pal_sock_connect(&pal, &a, port));
    for (int i = 0; i < 100 && r == IOTC_PAL_PENDING; i++) {
        pal_wait(&pal, pal_now_ms(&pal) + 100U, IOTC_WAIT_WRITE);
        r = pal_sock_connect_poll(&pal);
    }
    TEST_ASSERT_EQUAL_INT(0, r);
    return accept(listener, NULL, NULL);
}

/* --- The socket ------------------------------------------------------------ */

static void test_connects_and_carries_bytes_both_ways(void)
{
    uint8_t buf[16];
    int peer;

    listen_on_loopback();
    peer = connect_to_listener();
    TEST_ASSERT_TRUE(peer >= 0);
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_WOULD_BLOCK, pal_sock_recv(&pal, buf, sizeof(buf)));   /* nothing yet: never blocks */

    TEST_ASSERT_EQUAL_INT(5, pal_sock_send(&pal, (const uint8_t *)"hello", 5));
    TEST_ASSERT_EQUAL_INT(5, (int)recv(peer, buf, sizeof(buf), 0));
    TEST_ASSERT_EQUAL_MEMORY("hello", buf, 5);

    TEST_ASSERT_EQUAL_INT(3, (int)send(peer, "abc", 3, 0));
    pal_wait(&pal, pal_now_ms(&pal) + 1000U, IOTC_WAIT_READ);
    TEST_ASSERT_EQUAL_INT(3, pal_sock_recv(&pal, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_MEMORY("abc", buf, 3);

    (void)close(peer);
    pal_wait(&pal, pal_now_ms(&pal) + 1000U, IOTC_WAIT_READ);
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_CLOSED, pal_sock_recv(&pal, buf, sizeof(buf)));
}

static void test_a_refused_connection_fails_in_the_poll(void)
{
    iotc_addr_t a = loopback();
    int r = IOTC_PAL_PENDING;

    listen_on_loopback();
    (void)close(listener);   /* nothing listens at the port now */
    listener = -1;
    TEST_ASSERT_EQUAL_INT(0, pal_sock_connect(&pal, &a, port));
    for (int i = 0; i < 100 && r == IOTC_PAL_PENDING; i++) {
        pal_wait(&pal, pal_now_ms(&pal) + 100U, IOTC_WAIT_WRITE);
        r = pal_sock_connect_poll(&pal);
    }
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR, r);
}

static void test_no_socket_is_an_error_not_a_crash(void)
{
    uint8_t b = 0;

    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR, pal_sock_send(&pal, &b, 1));
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR, pal_sock_recv(&pal, &b, 1));
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR, pal_sock_connect_poll(&pal));
    pal_sock_close(&pal);
}

/* HLT-6: not known before a connection, then counted over all of them. What
 * is sent again needs a network that loses: tests/unit/test_segments.c has
 * the packets, and this platform's number is the kernel's own. */
static void test_the_segments_are_counted_over_connections(void)
{
    uint32_t sent = 7;
    uint32_t resent = 7;

    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, pal_segments(&pal, &sent, &resent));
    listen_on_loopback();
    for (uint32_t i = 1; i <= 3U; i++) {
        uint8_t buf[4];
        int peer = connect_to_listener();

        TEST_ASSERT_TRUE(peer >= 0);
        TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_segments(&pal, &sent, &resent));
        TEST_ASSERT_EQUAL_UINT32(2U * i - 2U, sent);
        for (int n = 0; n < 2; n++) {           /* each has its own: the peer takes one first */
            TEST_ASSERT_EQUAL_INT(3, pal_sock_send(&pal, (const uint8_t *)"abc", 3));
            TEST_ASSERT_EQUAL_INT(3, (int)recv(peer, buf, sizeof(buf), 0));
        }
        TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_segments(&pal, &sent, &resent));
        TEST_ASSERT_EQUAL_UINT32(2U * i, sent);
        TEST_ASSERT_EQUAL_UINT32(0, resent);
        (void)close(peer);
        pal_sock_close(&pal);
        pal_sock_close(&pal);                   /* not twice */
        TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_segments(&pal, &sent, &resent));
        TEST_ASSERT_EQUAL_UINT32(2U * i, sent);
    }
}

/* --- Waiting and waking ---------------------------------------------------- */

static void test_the_wait_ends_at_its_deadline(void)
{
    uint32_t start = pal_now_ms(&pal);

    pal_wait(&pal, start + 50U, 0);
    TEST_ASSERT_UINT32_WITHIN(40, 70, pal_now_ms(&pal) - start);   /* 50 ms, give or take the scheduler */
}

static void test_a_deadline_already_past_doesnt_wait(void)
{
    uint32_t start = pal_now_ms(&pal);

    pal_wait(&pal, start - 1000U, 0);
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start < 20U);
}

static void *wake_later(void *arg)
{
    (void)arg;
    usleep(20000);
    pal_wake(&pal);
    return NULL;
}

static void test_a_wake_from_another_thread_ends_the_wait(void)
{
    pthread_t t;
    uint32_t start = pal_now_ms(&pal);

    TEST_ASSERT_EQUAL_INT(0, pthread_create(&t, NULL, wake_later, NULL));
    pal_wait(&pal, start + 5000U, 0);
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start < 1000U);
    (void)pthread_join(t, NULL);
}

static void test_a_wake_before_the_wait_isnt_lost_and_counts_once(void)
{
    uint32_t start = pal_now_ms(&pal);

    pal_wake(&pal);
    pal_wake(&pal);
    pal_wait(&pal, start + 5000U, 0);
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start < 1000U);
    start = pal_now_ms(&pal);
    pal_wait(&pal, start + 50U, 0);   /* both wakes were used up */
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start >= 30U);
}

/* A module's descriptor (iotc_pal_linux_watch()): a socket pair, the
 * module's end and the far end. */
static void test_a_watched_descriptor_ends_the_wait_when_readable(void)
{
    int sv[2];
    uint32_t start;

    TEST_ASSERT_EQUAL_INT(0, socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv));
    iotc_pal_linux_watch(&pal, sv[0], IOTC_WAIT_READ);
    start = pal_now_ms(&pal);
    pal_wait(&pal, start + 50U, 0);   /* nothing to read: the deadline */
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start >= 30U);
    TEST_ASSERT_EQUAL_INT(1, write(sv[1], "x", 1));
    start = pal_now_ms(&pal);
    pal_wait(&pal, start + 5000U, 0);
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start < 1000U);
    iotc_pal_linux_watch(&pal, -1, 0);
    (void)close(sv[0]);
    (void)close(sv[1]);
}

static void test_a_watched_descriptor_ends_the_wait_when_writable(void)
{
    int sv[2];
    uint32_t start;

    TEST_ASSERT_EQUAL_INT(0, socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv));
    iotc_pal_linux_watch(&pal, sv[0], IOTC_WAIT_WRITE);
    start = pal_now_ms(&pal);
    pal_wait(&pal, start + 5000U, 0);
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start < 1000U);
    iotc_pal_linux_watch(&pal, -1, 0);
    (void)close(sv[0]);
    (void)close(sv[1]);
}

static void test_a_watch_of_nothing_is_not_waited_for(void)
{
    int sv[2];
    uint32_t start;

    TEST_ASSERT_EQUAL_INT(0, socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv));
    TEST_ASSERT_EQUAL_INT(1, write(sv[1], "x", 1));   /* readable, and writable */
    iotc_pal_linux_watch(&pal, sv[0], 0);
    start = pal_now_ms(&pal);
    pal_wait(&pal, start + 50U, 0);
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start >= 30U);
    iotc_pal_linux_watch(&pal, -1, IOTC_WAIT_READ | IOTC_WAIT_WRITE);
    start = pal_now_ms(&pal);
    pal_wait(&pal, start + 50U, 0);
    TEST_ASSERT_TRUE(pal_now_ms(&pal) - start >= 30U);
    (void)close(sv[0]);
    (void)close(sv[1]);
}

/* --- Name resolution --------------------------------------------------------- */

static void test_an_address_resolves_at_once(void)
{
    iotc_addr_t a;

    TEST_ASSERT_EQUAL_INT(0, pal_resolve_start(&pal, "192.0.2.7"));
    TEST_ASSERT_EQUAL_INT(0, pal_resolve_poll(&pal, &a));
    TEST_ASSERT_EQUAL_UINT8(4, a.family);
    TEST_ASSERT_EQUAL_UINT8(7, a.addr[3]);
    TEST_ASSERT_EQUAL_INT(0, pal_resolve_start(&pal, "::1"));
    TEST_ASSERT_EQUAL_INT(0, pal_resolve_poll(&pal, &a));
    TEST_ASSERT_EQUAL_UINT8(6, a.family);
    TEST_ASSERT_EQUAL_UINT8(1, a.addr[15]);
}

static void test_localhost_resolves_through_the_loop(void)
{
    iotc_addr_t a;
    int r = IOTC_PAL_PENDING;

    TEST_ASSERT_EQUAL_INT(0, pal_resolve_start(&pal, "localhost"));   /* the hosts file, as the system does */
    for (int i = 0; i < 100 && r == IOTC_PAL_PENDING; i++) {
        r = pal_resolve_poll(&pal, &a);
        if (r == IOTC_PAL_PENDING) {
            pal_wait(&pal, pal_now_ms(&pal) + 100U, 0);
        }
    }
    TEST_ASSERT_EQUAL_INT(0, r);
    TEST_ASSERT_EQUAL_UINT8(4, a.family);   /* IPv4 first */
    TEST_ASSERT_EQUAL_UINT8(127, a.addr[0]);
}

/* --- The rest ------------------------------------------------------------------ */

static void test_random_bytes_differ(void)
{
    uint8_t a[16];
    uint8_t b[16];

    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_random(&pal, a, sizeof(a)));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_random(&pal, b, sizeof(b)));
    TEST_ASSERT_TRUE(memcmp(a, b, sizeof(a)) != 0);
}

static void test_the_wall_clock_is_known(void)
{
    int64_t now = 0;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_wall_time(&pal, &now));
    TEST_ASSERT_TRUE(now > 1767225600);   /* after 2026-01-01 */
}

static void test_the_token_library_is_loaded_by_path(void)
{
    void *functions = NULL;
    const char *module = getenv("IOTC_TEST_PKCS11");

    TEST_ASSERT_NOT_NULL(module);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_pkcs11(&pal, module, &functions));
    TEST_ASSERT_NOT_NULL(functions);
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, pal_pkcs11(&pal, "/nonexistent/lib.so", &functions));
    TEST_ASSERT_NULL(functions);
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, pal_pkcs11(&pal, NULL, &functions));
}

static void test_the_log_is_a_json_line_on_its_fd(void)
{
    const iotc_log_field_t f[2] = {
        { IOTC_KEY_STATE, IOTC_FIELD_NAME, { .u32 = 5 } },
        { IOTC_KEY_REASON, IOTC_FIELD_NAME, { .u32 = 0 } },
    };
    const iotc_log_event_t e = { IOTC_LOG_INFO, IOTC_LOG_CONN_STATE, f, 2 };
    char line[256];
    ssize_t n;

    pal_log(&pal, &e);
    n = read(log_pipe[0], line, sizeof(line) - 1U);
    TEST_ASSERT_TRUE(n > 0);
    line[n] = '\0';
    TEST_ASSERT_EQUAL_STRING(
        "{\"level\":\"info\",\"module\":\"core\",\"event\":\"conn.state\",\"state\":\"connected\",\"reason\":\"none\"}\n",
        line);
}

#define LOG_LINES 200U   /* more than a pipe of one page takes */

static void log_lines(void)
{
    const iotc_log_field_t f = { IOTC_KEY_VERSION, IOTC_FIELD_U32, { .u32 = 1 } };
    const iotc_log_event_t e = { IOTC_LOG_INFO, IOTC_LOG_CONTRACT, &f, 1 };

    for (unsigned int i = 0; i < LOG_LINES; i++) {
        pal_log(&pal, &e);
    }
}

/* The lines there are until the pipe is empty, or closed if it waits. */
static unsigned int lines_in_the_pipe(void)
{
    char buf[1024];
    unsigned int lines = 0;
    ssize_t n;

    while ((n = read(log_pipe[0], buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < n; i++) {
            lines += buf[i] == '\n' ? 1U : 0U;
        }
    }
    return lines;
}

static volatile sig_atomic_t ticks;

static void on_tick(int sig)
{
    (void)sig;
    ticks++;
}

static void *read_late(void *arg)
{
    const struct timespec late = { 0, 50000000 };

    (void)nanosleep(&late, NULL);
    *(unsigned int *)arg = lines_in_the_pipe();
    return NULL;
}

/* A write that waits for the reader ends when a signal comes: the line was
 * dropped. */
static void test_a_signal_loses_no_log_line(void)
{
    const struct itimerval every = { { 0, 2000 }, { 0, 2000 } };
    const struct itimerval never = { { 0, 0 }, { 0, 0 } };
    struct sigaction sa;
    struct sigaction before;
    sigset_t alarm;
    unsigned int lines = 0;
    pthread_t t;

    TEST_ASSERT_TRUE(fcntl(log_pipe[1], F_SETPIPE_SZ, 4096) >= 0);
    TEST_ASSERT_EQUAL_INT(0, fcntl(log_pipe[0], F_SETFL, 0));   /* both ends wait */
    TEST_ASSERT_EQUAL_INT(0, fcntl(log_pipe[1], F_SETFL, 0));
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_tick;   /* no SA_RESTART, as iotc-ref's */
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGALRM, &sa, &before));
    (void)sigemptyset(&alarm);
    (void)sigaddset(&alarm, SIGALRM);
    (void)pthread_sigmask(SIG_BLOCK, &alarm, NULL);   /* the reader's thread: this one gets the signals */
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&t, NULL, read_late, &lines));
    (void)pthread_sigmask(SIG_UNBLOCK, &alarm, NULL);
    ticks = 0;
    (void)setitimer(ITIMER_REAL, &every, NULL);
    log_lines();
    (void)setitimer(ITIMER_REAL, &never, NULL);
    (void)close(log_pipe[1]);   /* the reader's end */
    log_pipe[1] = -1;
    (void)pthread_join(t, NULL);
    (void)sigaction(SIGALRM, &before, NULL);
    TEST_ASSERT_TRUE(ticks > 0);
    TEST_ASSERT_EQUAL_UINT(LOG_LINES, lines);
    TEST_ASSERT_EQUAL_UINT32(0, iotc_pal_linux_log_lost(&pal));
}

static void test_log_lines_that_are_refused_are_counted(void)
{
    unsigned int lines;

    TEST_ASSERT_TRUE(fcntl(log_pipe[1], F_SETPIPE_SZ, 4096) >= 0);
    log_lines();   /* setUp()'s pipe doesn't wait */
    lines = lines_in_the_pipe();
    TEST_ASSERT_TRUE(lines > 0U && lines < LOG_LINES);
    TEST_ASSERT_EQUAL_UINT32(LOG_LINES - lines, iotc_pal_linux_log_lost(&pal));
}

static void test_the_device_info_has_the_model(void)
{
    char buf[64];
    iotc_json_writer_t w;
    size_t len;

    iotc_json_begin(&w, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_device_info(&pal, &w));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_finish(&w, &len));
    TEST_ASSERT_EQUAL_STRING_LEN("{\"model\":\"SX100\"}", buf, len);
    TEST_ASSERT_EQUAL_size_t(17, len);
}

static void test_the_device_info_has_the_boot_reason_once_told(void)
{
    char buf[96];
    iotc_json_writer_t w;
    size_t len;

    iotc_pal_linux_set_boot_reason(&pal, "reset");
    iotc_json_begin(&w, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_device_info(&pal, &w));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_finish(&w, &len));
    TEST_ASSERT_EQUAL_size_t(43, len);
    TEST_ASSERT_EQUAL_STRING_LEN("{\"model\":\"SX100\",\"boot\":{\"reason\":\"reset\"}}", buf, len);
    iotc_pal_linux_set_boot_reason(&pal, NULL);
}

/* Linux has a program's figures in no one place: nothing, and the report
 * goes without the part (HLT-9). */
static void test_the_health_part_is_empty(void)
{
    char buf[64];
    iotc_json_writer_t w;

    iotc_json_begin(&w, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_health(&pal, &w));
    TEST_ASSERT_TRUE(iotc_json_empty(&w));
}

/* --- Storage (CFG-6) --------------------------------------------------------------- */

static void test_without_a_state_dir_nothing_is_stored(void)
{
    uint8_t buf[8];
    size_t len = 1;
    iotc_blob_t part = { (const uint8_t *)"x", 1 };

    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, pal_store_write(&pal, "mqtt", &part, 1));
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, pal_store_read(&pal, "mqtt", buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_size_t(0, len);
    pal_store_erase(&pal, "mqtt");
}

static void test_a_record_is_a_file_written_whole_read_back_and_erased(void)
{
    char dir[] = "/tmp/iotc-store-XXXXXX";
    char path[64];
    uint8_t buf[16];
    size_t len = 0;
    const iotc_blob_t parts[2] = { { (const uint8_t *)"head", 4 }, { (const uint8_t *)"body", 4 } };
    const iotc_blob_t again = { (const uint8_t *)"new", 3 };

    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    pal.cfg.state_dir = dir;
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, pal_store_read(&pal, "mqtt", buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_store_write(&pal, "mqtt", parts, 2));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_store_read(&pal, "mqtt", buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_size_t(8, len);
    TEST_ASSERT_EQUAL_MEMORY("headbody", buf, 8);
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, pal_store_read(&pal, "mqtt", buf, 4, &len));
    /* A part of a record, from an offset: what there is of it. */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_store_read_at(&pal, "mqtt", 4, buf, 3, &len));
    TEST_ASSERT_EQUAL_size_t(3, len);
    TEST_ASSERT_EQUAL_MEMORY("bod", buf, 3);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_store_read_at(&pal, "mqtt", 6, buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_size_t(2, len);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_store_read_at(&pal, "mqtt", 20, buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_size_t(0, len);
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, pal_store_read_at(&pal, "none", 0, buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_store_write(&pal, "mqtt", &again, 1));   /* replaced, not appended */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, pal_store_read(&pal, "mqtt", buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_MEMORY("new", buf, len);
    (void)snprintf(path, sizeof(path), "%s/mqtt.tmp", dir);
    TEST_ASSERT_NOT_EQUAL_INT(0, access(path, F_OK));   /* renamed over the record */

    /* Names other than the contract's would be paths. */
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, pal_store_write(&pal, "../mqtt", parts, 2));
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, pal_store_read(&pal, "../mqtt", buf, sizeof(buf), &len));
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, pal_store_read_at(&pal, "../mqtt", 0, buf, sizeof(buf), &len));

    pal_store_erase(&pal, "mqtt");
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, pal_store_read(&pal, "mqtt", buf, sizeof(buf), &len));
    pal.cfg.state_dir = NULL;
    TEST_ASSERT_EQUAL_INT(0, rmdir(dir));   /* nothing left behind */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_connects_and_carries_bytes_both_ways);
    RUN_TEST(test_a_refused_connection_fails_in_the_poll);
    RUN_TEST(test_no_socket_is_an_error_not_a_crash);
    RUN_TEST(test_the_segments_are_counted_over_connections);
    RUN_TEST(test_the_wait_ends_at_its_deadline);
    RUN_TEST(test_a_deadline_already_past_doesnt_wait);
    RUN_TEST(test_a_wake_from_another_thread_ends_the_wait);
    RUN_TEST(test_a_wake_before_the_wait_isnt_lost_and_counts_once);
    RUN_TEST(test_a_watched_descriptor_ends_the_wait_when_readable);
    RUN_TEST(test_a_watched_descriptor_ends_the_wait_when_writable);
    RUN_TEST(test_a_watch_of_nothing_is_not_waited_for);
    RUN_TEST(test_an_address_resolves_at_once);
    RUN_TEST(test_localhost_resolves_through_the_loop);
    RUN_TEST(test_random_bytes_differ);
    RUN_TEST(test_the_wall_clock_is_known);
    RUN_TEST(test_the_token_library_is_loaded_by_path);
    RUN_TEST(test_the_log_is_a_json_line_on_its_fd);
    RUN_TEST(test_a_signal_loses_no_log_line);
    RUN_TEST(test_log_lines_that_are_refused_are_counted);
    RUN_TEST(test_the_device_info_has_the_model);
    RUN_TEST(test_the_device_info_has_the_boot_reason_once_told);
    RUN_TEST(test_the_health_part_is_empty);
    RUN_TEST(test_without_a_state_dir_nothing_is_stored);
    RUN_TEST(test_a_record_is_a_file_written_whole_read_back_and_erased);
    return UNITY_END();
}
