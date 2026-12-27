/* The health report's calls from other tasks (HLT-4; api-design.md, 48.3),
 * on real threads while reports go: a count lost or a problem mixed up,
 * for want of pal_lock(), fails the test. The client is played here: it is
 * always connected, and acknowledges each report a step later. */
#include <pthread.h>
#include <string.h>

#include "iotc/iotc_health.h"
#include "iotc_pal.h"
#include "unity.h"

#define THREADS 4
#define CALLS 20000U

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static iotc_health_t health;
static iotc_t client;
static uint32_t sent;               /* the report on its way, or 0 */
static char last[IOTC_HEALTH_PAYLOAD_MAX + 1];

/* --- The client and the platform ---------------------------------------------- */

void pal_lock(iotc_pal_t *p) { (void)p; (void)pthread_mutex_lock(&lock); }
void pal_unlock(iotc_pal_t *p) { (void)p; (void)pthread_mutex_unlock(&lock); }
void pal_wake(iotc_pal_t *p) { (void)p; }
uint32_t pal_now_ms(iotc_pal_t *p) { (void)p; return 0; }
iotc_status_t pal_random(iotc_pal_t *p, uint8_t *b, size_t n) { (void)p; memset(b, 0, n); return IOTC_OK; }
iotc_status_t pal_health(iotc_pal_t *p, iotc_json_writer_t *w) { (void)p; (void)w; return IOTC_OK; }

void iotc_stats(const iotc_t *c, iotc_stats_t *out) { (void)c; memset(out, 0, sizeof(*out)); }
void iotc_peaks_take(iotc_t *c, iotc_peaks_t *out) { (void)c; memset(out, 0, sizeof(*out)); }
const char *iotc_serial(const iotc_t *c) { (void)c; return "SX1"; }
iotc_status_t iotc_attach(iotc_t *c, iotc_module_t *m) { (void)c; (void)m; return IOTC_OK; }
iotc_pal_t *iotc_module_pal(const iotc_t *c) { (void)c; return NULL; }
bool iotc_module_name_ok(const char *name) { return name != NULL; }
bool iotc_module_topic_ok(const iotc_t *c, const char *t, size_t n, bool f) { (void)c; (void)t; (void)n; (void)f; return true; }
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
    (void)c, (void)level, (void)id, (void)fields, (void)n;
}

iotc_status_t iotc_module_publish(iotc_t *c, const iotc_module_t *m, const iotc_msg_t *msg, uint32_t *id)
{
    static uint32_t ids;

    (void)c, (void)m;
    if (msg == NULL || id == NULL) {
        return IOTC_E_ARG;   /* the module gives both */
    }
    memcpy(last, msg->payload, msg->payload_len);
    last[msg->payload_len] = '\0';
    sent = ++ids;
    *id = sent;
    return IOTC_OK;
}

/* --- The test ---------------------------------------------------------------------- */

void setUp(void) {}
void tearDown(void) {}

static void *task(void *arg)
{
    const char *code = arg;

    for (uint32_t i = 0; i < CALLS; i++) {
        iotc_health_work(&health, 2, 1);
        (void)iotc_health_problem(&health, code, (i & 1U) == 0U);
        (void)iotc_health_problem(&health, "shared", true);
    }
    return NULL;
}

static void step(uint32_t *now)
{
    *now += 300000U;                /* so that each change may go */
    (void)health.m.on_step(&health.m, *now);
    if (sent != 0U) {
        iotc_event_t e;

        memset(&e, 0, sizeof(e));
        e.type = IOTC_EV_PUBLISHED;
        e.u.published.id = sent;
        e.u.published.result = IOTC_PUB_ACKNOWLEDGED;
        sent = 0;
        health.m.on_event(&health.m, &e);
    }
}

static void test_other_tasks_may_call_while_reports_go(void)
{
    static char codes[THREADS][3] = { "p1", "p2", "p3", "p4" };
    iotc_health_config_t cfg;
    pthread_t t[THREADS];
    uint32_t now = 0;

    memset(&cfg, 0, sizeof(cfg));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_health_init(&health, &client, &cfg));
    for (size_t i = 0; i < THREADS; i++) {
        TEST_ASSERT_EQUAL_INT(0, pthread_create(&t[i], NULL, task, codes[i]));
    }
    for (unsigned int i = 0; i < 2000U; i++) {
        step(&now);
    }
    for (size_t i = 0; i < THREADS; i++) {
        TEST_ASSERT_EQUAL_INT(0, pthread_join(t[i], NULL));
    }
    for (unsigned int i = 0; i < 40U; i++) {   /* two regular reports: the last ends, then none */
        step(&now);
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(last, "\"app\":{\"expected\":160000,\"done\":80000}"), last);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(last, "\"problems\":[{\"code\":\"shared\","), last);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(last, "\"count\":80000}]"), last);   /* the others have ended */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_other_tasks_may_call_while_reports_go);
    return UNITY_END();
}
