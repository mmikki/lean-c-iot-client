/*
 * The forwarding module's Linux part (src/fwd/fwd_linux.c): the local file
 * (FWD-33, api/schemas/fwd-local.schema.json), and the local socket on a
 * Unix socket that the test listens on.
 */
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "iotc/iotc_fwd_linux.h"
#include "iotc_pal_linux.h"
#include "unity.h"

static char dir[64];
static char path[128];
static char pass_path[128];
static char buf[4096];
static iotc_fwd_config_t cfg;
static iotc_json_t rules;
static iotc_fwd_why_t why;

void setUp(void)
{
    (void)snprintf(dir, sizeof(dir), "/tmp/iotc-fwd-XXXXXX");
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    (void)snprintf(path, sizeof(path), "%s/forwarder.json", dir);
    (void)snprintf(pass_path, sizeof(pass_path), "%s/forwarder.pass", dir);
    memset(&cfg, 0, sizeof(cfg));
    why = IOTC_FWD_WHY_BUILD;
}

void tearDown(void)
{
    char sock[128];

    (void)snprintf(sock, sizeof(sock), "%s/mqtt.sock", dir);
    (void)unlink(path);
    (void)unlink(pass_path);
    (void)unlink(sock);
    (void)rmdir(dir);
}

static void write_file(const char *p, const char *text)
{
    FILE *f = fopen(p, "w");

    if (f == NULL) {
        TEST_FAIL_MESSAGE("can't write the file");
        return;
    }
    size_t n = fwrite(text, 1, strlen(text), f);
    int closed = fclose(f);   /* before any assertion, which may not return */

    TEST_ASSERT_EQUAL_size_t(strlen(text), n);
    TEST_ASSERT_EQUAL_INT(0, closed);
}

static iotc_status_t load(const char *text)
{
    write_file(path, text);
    return iotc_fwd_linux_load(path, buf, sizeof(buf), &cfg, &rules, &why);
}

/* --- The local file ---------------------------------------------------------------- */

static void test_the_schemas_example_is_read_whole(void)
{
    char text[1024];
    const char *name = NULL;
    size_t name_len = 0;

    write_file(pass_path, "s3cret\n");
    (void)snprintf(text, sizeof(text),
                   "{\"v\":1,\"local\":{\"broker\":\"unix:/run/mosquitto/mqtt.sock\",\"username\":\"iotc-forwarder\","
                   "\"password_file\":\"%s\",\"client_id\":\"fwd-1\",\"keep_alive_s\":30,\"session_expiry_s\":3600},"
                   "\"namespaces\":{\"local_up\":\"up/\",\"local_down\":\"down/\",\"cloud_up\":\"d2c/{serial}/f/\","
                   "\"cloud_down\":\"c2d/{serial}/f/\"},"
                   "\"memory\":{\"window\":8,\"down_buffer_kib\":64,\"max_message_kib\":4},"
                   "\"limits\":{\"max_rules\":4,\"publish_per_s\":50,\"app_reserved_slots\":2},"
                   "\"diagnostics\":{\"stall_report_ms\":250},"
                   "\"fwd\":{\"rules\":[{\"name\":\"t\",\"dir\":\"up\",\"from\":\"#\",\"to\":\"{#}\"}]}}",
                   pass_path);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, load(text));
    TEST_ASSERT_EQUAL_STRING("unix:/run/mosquitto/mqtt.sock", cfg.broker);
    TEST_ASSERT_EQUAL_STRING("iotc-forwarder", cfg.username);
    TEST_ASSERT_EQUAL_STRING("s3cret", cfg.password);   /* without its newline */
    TEST_ASSERT_EQUAL_STRING("fwd-1", cfg.client_id);
    TEST_ASSERT_EQUAL_UINT16(30, cfg.keep_alive_s);
    TEST_ASSERT_EQUAL_UINT32(3600, cfg.session_expiry_s);
    TEST_ASSERT_EQUAL_STRING("up/", cfg.ns.local_up);
    TEST_ASSERT_EQUAL_STRING("c2d/{serial}/f/", cfg.ns.cloud_down);
    TEST_ASSERT_EQUAL_UINT16(8, cfg.window);
    TEST_ASSERT_EQUAL_UINT32(65536, cfg.down_buffer);
    TEST_ASSERT_EQUAL_UINT32(4096, cfg.max_message);
    TEST_ASSERT_EQUAL_UINT16(4, cfg.max_rules);
    TEST_ASSERT_EQUAL_UINT16(50, cfg.publish_per_s);
    TEST_ASSERT_EQUAL_UINT16(2, cfg.app_reserved_slots);
    TEST_ASSERT_EQUAL_UINT32(250, cfg.stall_report_ms);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_str(&rules, "rules[0].name", &name, &name_len));
    TEST_ASSERT_EQUAL_MEMORY("t", name, name_len);
}

static void test_the_least_file_leaves_the_defaults_and_no_rules(void)
{
    iotc_json_t arr;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, load("{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"}}"));
    TEST_ASSERT_EQUAL_STRING("127.0.0.1:1883", cfg.broker);
    TEST_ASSERT_NULL(cfg.client_id);
    TEST_ASSERT_NULL(cfg.password);
    TEST_ASSERT_NULL(cfg.ns.local_up);
    TEST_ASSERT_EQUAL_UINT16(0, cfg.window);   /* iotc_fwd_init()'s defaults */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_arr(&rules, "rules", &arr));
}

static void test_files_the_schema_refuses_are_refused(void)
{
    static const char *const bad[] = {
        "{\"v\":1}",                                                               /* no local */
        "{\"v\":2,\"local\":{\"broker\":\"127.0.0.1:1883\"}}",                     /* a version unknown */
        "{\"local\":{\"broker\":\"127.0.0.1:1883\"}}",
        "{\"v\":1,\"local\":{}}",                                                  /* no broker */
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\",\"port\":1}}",          /* a member unknown */
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"extra\":{}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\",\"broker\":\"127.0.0.1:1884\"}}",   /* twice */
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\",\"keep_alive_s\":4}}",  /* out of range */
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"memory\":{\"window\":0}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"memory\":{\"max_message_kib\":257}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"limits\":{\"app_reserved_slots\":0}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"diagnostics\":{\"stall_report_ms\":0}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\",\"client_id\":\"a b\"}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\",\"username\":\"a\\\\b\"}}",   /* an escape */
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"memory\":{\"window\":\"8\"}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"fwd\":[]}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\",\"session_expiry_s\":59}}",                        /* each member's bounds */
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\",\"client_id\":\"\"}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\",\"client_id\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\",\"username\":7}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"namespaces\":{\"local_up\":\"a/\",\"other\":\"b/\"}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"namespaces\":{\"local_down\":1}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"namespaces\":{\"cloud_up\":1}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"namespaces\":{\"cloud_down\":1}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"namespaces\":[]}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"memory\":{\"down_buffer_kib\":0}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"memory\":{\"down_buffer_kib\":65537}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"memory\":{\"max_message_kib\":0}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"memory\":{\"other\":1}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"limits\":{\"max_rules\":65}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"limits\":{\"publish_per_s\":0}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"limits\":{\"publish_per_s\":10001}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"diagnostics\":{\"other\":1}}",
        "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"},\"diagnostics\":{\"stall_report_ms\":600001}}",
        "not json",
    };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        why = IOTC_FWD_WHY_BUILD;
        TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_E_FORMAT, load(bad[i]), bad[i]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_FWD_WHY_INVALID, why, bad[i]);
    }
}

static void test_missing_and_large_files(void)
{
    char small[16];
    char text[256];

    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, iotc_fwd_linux_load(path, buf, sizeof(buf), &cfg, &rules, &why));
    write_file(path, "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\"}}");
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_fwd_linux_load(path, small, sizeof(small), &cfg, &rules, &why));
    (void)snprintf(text, sizeof(text),
                   "{\"v\":1,\"local\":{\"broker\":\"127.0.0.1:1883\",\"password_file\":\"%s\"}}", pass_path);
    TEST_ASSERT_EQUAL_INT(IOTC_E_NOT_FOUND, load(text));   /* the password file */
}

/* --- The local socket ------------------------------------------------------------------- */

static void test_only_local_brokers_are_taken(void)
{
    static const char *const bad[] = {
        "10.0.0.1:1883", "broker.test:1883", "127.0.0.1", "127.0.0.1:0", "127.0.0.1:65536", "127.0.0.1:x",
        "[::2]:1883", "unix:relative", "tcp://127.0.0.1:1883",
        ":1883", "127.0.0.1:", "127.0.0.1:123456", "127.0.0.1:12x",
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa:1883",   /* a host too long */
        "unix:/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
    };
    static const char *const good[] = { "127.0.0.1:1883", "127.1.2.3:1", "[::1]:1883", "unix:/run/m.sock" };
    iotc_pal_t pal;
    iotc_fwd_linux_t l;
    iotc_fwd_transport_t t;

    memset(&pal, 0, sizeof(pal));
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        cfg.broker = bad[i];
        TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_E_ARG, iotc_fwd_linux_transport(&l, &pal, &cfg, &t), bad[i]);
    }
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        cfg.broker = good[i];
        TEST_ASSERT_EQUAL_INT_MESSAGE(IOTC_OK, iotc_fwd_linux_transport(&l, &pal, &cfg, &t), good[i]);
    }
}

static void test_a_unix_socket_carries_bytes_both_ways(void)
{
    char broker[160];
    struct sockaddr_un un;
    iotc_pal_t pal;
    iotc_fwd_linux_t l;
    iotc_fwd_transport_t t;
    uint8_t in[8];
    int server;
    int peer;
    int r;

    memset(&un, 0, sizeof(un));
    un.sun_family = AF_UNIX;
    (void)snprintf(un.sun_path, sizeof(un.sun_path), "%s/mqtt.sock", dir);
    server = socket(AF_UNIX, SOCK_STREAM, 0);
    TEST_ASSERT_TRUE(server >= 0);
    TEST_ASSERT_EQUAL_INT(0, bind(server, (struct sockaddr *)&un, sizeof(un)));
    TEST_ASSERT_EQUAL_INT(0, listen(server, 1));

    memset(&pal, 0, sizeof(pal));
    (void)snprintf(broker, sizeof(broker), "unix:%s", un.sun_path);
    cfg.broker = broker;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_fwd_linux_transport(&l, &pal, &cfg, &t));
    r = t.open(t.ctx);
    TEST_ASSERT_TRUE(r == 0 || r == IOTC_PAL_PENDING);
    peer = accept(server, NULL, NULL);
    TEST_ASSERT_TRUE(peer >= 0);
    TEST_ASSERT_EQUAL_INT(0, t.connected(t.ctx));
    t.watch(t.ctx, IOTC_WAIT_READ);
    TEST_ASSERT_EQUAL_INT(l.fd, pal.watch_fd);
    TEST_ASSERT_EQUAL_UINT(IOTC_WAIT_READ, pal.watch_want);

    TEST_ASSERT_EQUAL_INT(IOTC_PAL_WOULD_BLOCK, t.recv(t.ctx, in, sizeof(in)));
    TEST_ASSERT_EQUAL_INT(3, t.send(t.ctx, (const uint8_t *)"abc", 3));
    TEST_ASSERT_EQUAL_INT(3, (int)read(peer, in, sizeof(in)));
    TEST_ASSERT_EQUAL_MEMORY("abc", in, 3);
    TEST_ASSERT_EQUAL_INT(2, (int)write(peer, "xy", 2));
    TEST_ASSERT_EQUAL_INT(2, t.recv(t.ctx, in, sizeof(in)));
    TEST_ASSERT_EQUAL_MEMORY("xy", in, 2);

    (void)close(peer);
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_CLOSED, t.recv(t.ctx, in, sizeof(in)));
    t.close(t.ctx);
    TEST_ASSERT_EQUAL_INT(-1, l.fd);
    TEST_ASSERT_EQUAL_INT(-1, pal.watch_fd);
    (void)close(server);
}

static void test_no_broker_listening_fails_to_open(void)
{
    char broker[160];
    iotc_pal_t pal;
    iotc_fwd_linux_t l;
    iotc_fwd_transport_t t;

    memset(&pal, 0, sizeof(pal));
    (void)snprintf(broker, sizeof(broker), "unix:%s/mqtt.sock", dir);
    cfg.broker = broker;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_fwd_linux_transport(&l, &pal, &cfg, &t));
    TEST_ASSERT_EQUAL_INT(IOTC_PAL_ERROR, t.open(t.ctx));
    TEST_ASSERT_EQUAL_INT(-1, l.fd);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_schemas_example_is_read_whole);
    RUN_TEST(test_the_least_file_leaves_the_defaults_and_no_rules);
    RUN_TEST(test_files_the_schema_refuses_are_refused);
    RUN_TEST(test_missing_and_large_files);
    RUN_TEST(test_only_local_brokers_are_taken);
    RUN_TEST(test_a_unix_socket_carries_bytes_both_ways);
    RUN_TEST(test_no_broker_listening_fails_to_open);
    return UNITY_END();
}
