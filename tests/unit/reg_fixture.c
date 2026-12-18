/* The registration module over the connected client fixture
 * (reg_fixture.h). */
#include <stdio.h>
#include <string.h>

#include "reg_fixture.h"
#include "transport.h"

iotc_reg_t reg;
iotc_reg_config_t rcfg;
iotc_reg_event_t reg_events[16];
unsigned int n_reg_events;
char refused_reason[IOTC_REG_REASON_MAX + 1];
char held_reason[IOTC_REG_REASON_MAX + 1];
char req[9];
unsigned int section_calls;
iotc_status_t section_status;
void (*also_on_reg_event)(const iotc_reg_event_t *e);
void (*after_reg_defaults)(void);
void (*before_reg)(void);
bool with_config_sub;

static iotc_status_t write_app(iotc_json_writer_t *w, void *ctx)
{
    (void)ctx;
    section_calls++;
    iotc_json_str(w, "version", "0.4.1");
    return section_status;
}

static iotc_status_t write_big(iotc_json_writer_t *w, void *ctx)
{
    static char big[IOTC_REG_PAYLOAD_MAX];
    (void)ctx;
    memset(big, 'x', sizeof(big) - 1U);
    iotc_json_str(w, "blob", big);
    return IOTC_OK;
}

iotc_reg_section_t sections[2] = {
    { "app", write_app, NULL },
    { "big", write_big, NULL },
};

static void on_reg_event(void *ctx, const iotc_reg_event_t *e)
{
    (void)ctx;
    if (n_reg_events < sizeof(reg_events) / sizeof(reg_events[0])) {
        reg_events[n_reg_events++] = *e;
    }
    if (e->type == IOTC_REG_EV_REFUSED) {
        snprintf(refused_reason, sizeof(refused_reason), "%s", e->reason);
    }
    if (e->type == IOTC_REG_EV_HELD) {
        snprintf(held_reason, sizeof(held_reason), "%s", e->reason != NULL ? e->reason : "(none)");
    }
    if (also_on_reg_event != NULL) {
        also_on_reg_event(e);
    }
}

iotc_status_t example_platform(iotc_json_writer_t *w)
{
    iotc_json_str(w, "model", "sensor-x");
    iotc_json_str(w, "fw", "1.2.0");
    iotc_json_obj(w, "boot");
    iotc_json_u32(w, "count", 17);
    iotc_json_str(w, "reason", "watchdog");
    iotc_json_end(w);
    return IOTC_OK;
}

void reg_defaults(void)
{
    memset(&reg, 0, sizeof(reg));
    memset(&rcfg, 0, sizeof(rcfg));
    rcfg.sections = sections;
    rcfg.n_sections = 1;
    rcfg.ack_timeout_ms = 2000;
    rcfg.on_event = on_reg_event;
    n_reg_events = 0;
    refused_reason[0] = '\0';
    held_reason[0] = '\0';
    section_calls = 0;
    section_status = IOTC_OK;
    iotc_transport_plain_tls_version = 0x0304U;
    cfg.backoff.refused_ms = REFUSED_MS;
    cfg.keep_alive_s = 3600;   /* no PINGREQ within any test's time */
    if (after_reg_defaults != NULL) {
        after_reg_defaults();
    }
}

void attach_reg(void)
{
    if (before_reg != NULL) {
        before_reg();
    }
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_reg_init(&reg, &client, &rcfg));
}

void connected_with_reg(void)
{
    reg_defaults();
    after_init = attach_reg;
    connected();
}

unsigned int count_reg(iotc_reg_event_type_t type)
{
    unsigned int n = 0;
    for (unsigned int i = 0; i < n_reg_events; i++) {
        n += reg_events[i].type == type ? 1U : 0U;
    }
    return n;
}

void subacks_with(uint8_t ack_code, uint8_t config_code)
{
    uint16_t config_id = with_config_sub ? sent_sub(0x80, TOPIC_CONFIG) : 0U;
    uint16_t ack_id = sent_sub(0x80, TOPIC_ACK);

    fake_broker_suback(&pal, ack_id, ack_code, NULL);
    if (with_config_sub) {
        fake_broker_suback(&pal, config_id, config_code, NULL);
    }
    (void)settle();
}

void subacks(void)
{
    subacks_with(0, 0);
}

fake_publish_t registration(void)
{
    fake_publish_t p = sent_publish();
    iotc_json_t j;
    const char *s;
    size_t n;

    TEST_ASSERT_EQUAL_STRING(TOPIC_REGISTER, p.topic);
    TEST_ASSERT_EQUAL_UINT8(0, p.qos);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_parse(&j, (const char *)p.payload, p.payload_len));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_json_get_str(&j, "req", &s, &n));
    TEST_ASSERT_EQUAL_size_t(8, n);
    memcpy(req, s, 8);
    req[8] = '\0';
    for (size_t i = 0; i < 8U; i++) {
        TEST_ASSERT_TRUE((req[i] >= '0' && req[i] <= '9') || (req[i] >= 'a' && req[i] <= 'f'));
    }
    return p;
}

void ack_json(const char *json)
{
    fake_broker_publish(&pal, TOPIC_ACK, json, strlen(json), 0, 0);
    (void)settle();
}

void ack(const char *id, const char *result, const char *reason)
{
    char json[256];

    if (reason != NULL) {
        snprintf(json, sizeof(json), "{\"v\":1,\"req\":\"%s\",\"result\":\"%s\",\"reason\":\"%s\"}", id, result,
                 reason);
    } else {
        snprintf(json, sizeof(json), "{\"v\":1,\"req\":\"%s\",\"result\":\"%s\",\"time\":\"2026-12-08T10:00:00Z\"}",
                 id, result);
    }
    ack_json(json);
}

void registered(void)
{
    connected_with_reg();
    subacks();
    (void)registration();
    ack(req, "stored", NULL);
    TEST_ASSERT_EQUAL_INT(IOTC_REG_REGISTERED, iotc_reg_state(&reg));
}

int last_log(const char *event)
{
    int found = -1;
    int i = -1;
    while ((i = fake_pal_find_log_from(&pal, event, i + 1)) >= 0) {
        found = i;
    }
    return found;
}

void run_until(uint32_t t)
{
    for (int i = 0; i < 100 && (int32_t)(t - pal.now_ms) > 0; i++) {
        uint32_t next = settle();
        pal.now_ms = (int32_t)(next - t) < 0 ? next : t;
    }
    (void)settle();
}

uint32_t next_registration(uint32_t sent_at, uint32_t limit_ms)
{
    uint32_t next = settle();

    /* At each deadline, the module's or the loop's own, until it sends. */
    while (nothing_more_sent()) {
        TEST_ASSERT_TRUE_MESSAGE(next - sent_at <= limit_ms, "no registration within the limit");
        pal.now_ms = next;
        next = settle();
    }
    (void)registration();
    return pal.now_ms - sent_at;
}
