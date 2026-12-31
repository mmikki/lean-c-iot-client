#include "played_client.h"

#include <pthread.h>
#include <string.h>

#include "iotc_pal.h"
#include "unity.h"

iotc_health_t health;
iotc_t client;
char last_report[IOTC_HEALTH_PAYLOAD_MAX + 1];
unsigned int reports;
unsigned int wakes;
char left_out[256];
bool segments_known;
uint32_t segments_sent, segments_resent;
iotc_status_t (*platform_part)(iotc_json_writer_t *w);
iotc_stats_t played_stats;
bool played_answers;

static pthread_mutex_t mutex;
static uint32_t clock_ms;
static uint32_t on_its_way;                 /* the report's ID, or 0 */

/* --- The platform and the client ------------------------------------------------ */

void pal_lock(iotc_pal_t *p) { (void)p; TEST_ASSERT_EQUAL_INT(0, pthread_mutex_lock(&mutex)); }
void pal_unlock(iotc_pal_t *p) { (void)p; TEST_ASSERT_EQUAL_INT(0, pthread_mutex_unlock(&mutex)); }
void pal_wake(iotc_pal_t *p) { (void)p; (void)__atomic_fetch_add(&wakes, 1U, __ATOMIC_RELAXED); }
uint32_t pal_now_ms(iotc_pal_t *p) { (void)p; return clock_ms; }
iotc_status_t pal_random(iotc_pal_t *p, uint8_t *b, size_t n) { (void)p; memset(b, 0, n); return IOTC_OK; }
iotc_status_t pal_health(iotc_pal_t *p, iotc_json_writer_t *w) { (void)p; return platform_part != NULL ? platform_part(w) : IOTC_OK; }

iotc_status_t pal_segments(iotc_pal_t *p, uint32_t *sent, uint32_t *resent)
{
    (void)p;
    *sent = segments_sent;
    *resent = segments_resent;
    return segments_known ? IOTC_OK : IOTC_E_NOT_FOUND;
}

void iotc_stats(const iotc_t *c, iotc_stats_t *out) { (void)c; *out = played_stats; }
void iotc_peaks_take(iotc_t *c, iotc_peaks_t *out) { (void)c; memset(out, 0, sizeof(*out)); }
const char *iotc_serial(const iotc_t *c) { (void)c; return "SX1"; }
iotc_status_t iotc_attach(iotc_t *c, iotc_module_t *m) { (void)c; (void)m; return IOTC_OK; }
iotc_pal_t *iotc_module_pal(const iotc_t *c) { (void)c; return NULL; }
bool iotc_module_name_ok(const char *name) { return name != NULL; }
bool iotc_module_topic_ok(const iotc_t *c, const char *t, size_t n, bool f) { (void)c; (void)t; (void)n; (void)f; return true; }
bool iotc_module_over_limit(const iotc_t *c) { (void)c; return false; }
bool iotc_module_config_waits(const iotc_t *c) { (void)c; return false; }
bool iotc_module_may_tell(const iotc_t *c) { (void)c; return true; }
void iotc_module_give_up(iotc_t *c, uint32_t id) { (void)c; (void)id; }
void iotc_module_traffic(const iotc_t *c, iotc_traffic_t *out) { (void)c; memset(out, 0, sizeof(*out)); }

void iotc_module_conn_info(const iotc_t *c, iotc_conn_info_t *out)
{
    (void)c;
    memset(out, 0, sizeof(*out));
    out->server_max_qos = 1;
}

void iotc_log(iotc_t *c, iotc_log_level_t level, iotc_log_id_t id, const iotc_log_field_t *fields, uint8_t n)
{
    (void)c, (void)level;
    if (id == IOTC_LOG_HEALTH_LEFT_OUT && n == 1U) {
        const size_t len = strlen(left_out);

        TEST_ASSERT_TRUE(len + fields[0].v.str.len + 2U <= sizeof(left_out));
        memcpy(&left_out[len], fields[0].v.str.s, fields[0].v.str.len);
        memcpy(&left_out[len + fields[0].v.str.len], " ", 2);
    }
}

iotc_status_t iotc_module_publish(iotc_t *c, const iotc_module_t *m, const iotc_msg_t *msg, uint32_t *id)
{
    static uint32_t ids;

    (void)c, (void)m;
    if (msg == NULL || id == NULL) {
        return IOTC_E_ARG;   /* the module gives both */
    }
    if (msg->payload_len > IOTC_HEALTH_PAYLOAD_MAX) {
        TEST_FAIL_MESSAGE("a report over its limit");
        return IOTC_E_ARG;
    }
    memcpy(last_report, msg->payload, msg->payload_len);
    last_report[msg->payload_len] = '\0';
    reports++;
    on_its_way = ++ids;
    *id = on_its_way;
    return IOTC_OK;
}

/* --- The test's side ---------------------------------------------------------------- */

void played_start(void)
{
    iotc_health_config_t cfg;
    pthread_mutexattr_t checks;

    memset(&cfg, 0, sizeof(cfg));
    memset(&played_stats, 0, sizeof(played_stats));
    TEST_ASSERT_EQUAL_INT(0, pthread_mutexattr_init(&checks));
    TEST_ASSERT_EQUAL_INT(0, pthread_mutexattr_settype(&checks, PTHREAD_MUTEX_ERRORCHECK));
    TEST_ASSERT_EQUAL_INT(0, pthread_mutex_init(&mutex, &checks));
    (void)pthread_mutexattr_destroy(&checks);
    clock_ms = 0;
    on_its_way = 0;
    reports = 0;
    wakes = 0;
    left_out[0] = '\0';
    segments_known = false;
    platform_part = NULL;
    played_answers = false;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_health_init(&health, &client, &cfg));
}

void played_step(void)
{
    (void)health.m.on_step(&health.m, clock_ms);
}

void played_run_s(uint32_t s)
{
    while (s > 0U) {
        const uint32_t part = s < 3600U ? s : 3600U;

        clock_ms += 1000U * part;
        s -= part;
        played_step();
        if (played_answers) {
            played_answer(true);
        }
    }
}

void played_answer(bool arrives)
{
    iotc_event_t e;

    if (on_its_way == 0U) {
        return;
    }
    memset(&e, 0, sizeof(e));
    e.type = IOTC_EV_PUBLISHED;
    e.u.published.id = on_its_way;
    e.u.published.result = arrives ? IOTC_PUB_ACKNOWLEDGED : IOTC_PUB_FAILED;
    on_its_way = 0;
    health.m.on_event(&health.m, &e);
}

void played_report(void)
{
    const unsigned int before = reports;

    played_answer(true);
    for (unsigned int i = 0; i < 1500U && reports == before; i++) {
        played_run_s(60);
    }
    TEST_ASSERT_EQUAL_UINT(before + 1U, reports);
}
