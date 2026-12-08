/* The module interface (CLOUD-4, REG-8; api-design.md, section 4.5): the
 * hooks, the gate on the application's publishes, and modules' own
 * publishes. */
#include <string.h>

#include "fixture.h"
#include "iotc/iotc_module.h"
#include "transport.h"

typedef struct {
    iotc_module_t m;            /* first: the hooks get it */
    char tag;
    unsigned int connected;
    unsigned int disconnected;
    bool session_present;
    unsigned int app_connected_before;      /* the application's events when the hook ran */
    unsigned int app_disconnected_before;
    iotc_event_type_t seen[MAX_EVENTS];
    unsigned int n_seen;
    unsigned int app_events_at_first;       /* the application's events when it saw its first */
    uint32_t deadline;          /* on_step returns it; 0: now + 1 h */
    bool close_on_disconnect;
} mod_t;

static mod_t a;
static mod_t b;
static char order[16];          /* which module's hook ran, in turn */
static size_t n_order;

static mod_t *mod(iotc_module_t *m)
{
    return (mod_t *)m;
}

static void on_connected(iotc_module_t *m, bool session_present)
{
    mod(m)->connected++;
    mod(m)->session_present = session_present;
    mod(m)->app_connected_before = count_events(IOTC_EV_CONNECTED);
    if (n_order < sizeof(order) - 1U) {
        order[n_order++] = mod(m)->tag;
    }
}

static void on_disconnected(iotc_module_t *m)
{
    mod(m)->disconnected++;
    mod(m)->app_disconnected_before = count_events(IOTC_EV_DISCONNECTED);
    if (mod(m)->close_on_disconnect) {
        iotc_module_gate(&client, m, false);
    }
}

static void on_mod_event(iotc_module_t *m, const iotc_event_t *e)
{
    if (mod(m)->n_seen == 0U) {
        mod(m)->app_events_at_first = n_events;
    }
    if (mod(m)->n_seen < MAX_EVENTS) {
        mod(m)->seen[mod(m)->n_seen++] = e->type;
    }
}

static uint32_t on_step(iotc_module_t *m, uint32_t now_ms)
{
    return mod(m)->deadline != 0U ? mod(m)->deadline : now_ms + 3600000U;
}

static void init_mod(mod_t *x, char tag)
{
    memset(x, 0, sizeof(*x));
    x->tag = tag;
    x->m.name = tag == 'a' ? "a" : "b";
    x->m.on_connected = on_connected;
    x->m.on_disconnected = on_disconnected;
    x->m.on_event = on_mod_event;
    x->m.on_step = on_step;
}

static void attach_both(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_attach(&client, &a.m));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_attach(&client, &b.m));
}

static void connected_with_modules(void)
{
    init_mod(&a, 'a');
    init_mod(&b, 'b');
    n_order = 0;
    memset(order, 0, sizeof(order));
    after_init = attach_both;
    connected();
}

/* --- Attaching -------------------------------------------------------------- */

static void test_modules_are_attached_before_the_first_step_and_once(void)
{
    init_mod(&a, 'a');
    init_mod(&b, 'b');
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_attach(&client, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_attach(NULL, &a.m));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_attach(&client, &a.m));
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_attach(&client, &a.m));
    (void)step();
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_attach(&client, &b.m));
}

/* --- Hooks ---------------------------------------------------------------------- */

static void test_modules_hear_of_a_connection_first_and_in_order(void)
{
    connected_with_modules();
    TEST_ASSERT_EQUAL_STRING("ab", order);
    TEST_ASSERT_EQUAL_UINT(1, a.connected);
    TEST_ASSERT_FALSE(a.session_present);
    TEST_ASSERT_EQUAL_UINT(0, a.app_connected_before);
    TEST_ASSERT_EQUAL_UINT(1, b.connected);
}

static void test_modules_see_every_event_before_the_application(void)
{
    unsigned int seen;

    connected_with_modules();
    seen = a.n_seen;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(seen + 1U, a.n_seen);
    TEST_ASSERT_EQUAL_INT(IOTC_EV_PUBLISHED, a.seen[a.n_seen - 1U]);
    TEST_ASSERT_EQUAL_UINT(0, a.app_events_at_first);   /* the first, before the application's */
}

static void test_modules_hear_of_a_lost_connection_once(void)
{
    connected_with_modules();
    lose();
    TEST_ASSERT_EQUAL_UINT(1, a.disconnected);
    TEST_ASSERT_EQUAL_UINT(0, a.app_disconnected_before);
    TEST_ASSERT_EQUAL_UINT(1, b.disconnected);

    pal.now_ms = client.deadline_ms;
    pal.resolve_result = IOTC_PAL_ERROR;   /* an attempt that fails isn't a connection lost */
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_UINT(1, a.disconnected);
}

static void test_a_modules_deadline_is_the_loops(void)
{
    connected_with_modules();
    a.deadline = pal.now_ms + 250U;
    TEST_ASSERT_EQUAL_UINT32(pal.now_ms + 250U, step());
    b.deadline = pal.now_ms + 100U;
    TEST_ASSERT_EQUAL_UINT32(pal.now_ms + 100U, step());
    a.deadline = 0;
    b.deadline = 0;
    TEST_ASSERT_TRUE(step() < pal.now_ms + 3600000U);   /* the keep-alive's comes first */
}

/* --- The gate (REG-8) --------------------------------------------------------------- */

static void test_a_closed_gate_fails_the_applications_publishes_at_once(void)
{
    connected_with_modules();
    iotc_module_gate(&client, &a.m, false);
    TEST_ASSERT_EQUAL_INT(IOTC_E_GATED, iotc_publish(&client, &msg, NULL));
    iotc_module_gate(&client, &a.m, true);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
}

static void test_the_gate_opens_when_every_module_that_closed_it_opens_it(void)
{
    connected_with_modules();
    iotc_module_gate(&client, &a.m, false);
    iotc_module_gate(&client, &a.m, false);   /* counts once */
    iotc_module_gate(&client, &b.m, false);
    iotc_module_gate(&client, &a.m, true);
    TEST_ASSERT_EQUAL_INT(IOTC_E_GATED, iotc_publish(&client, &msg, NULL));
    iotc_module_gate(&client, &b.m, true);
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    iotc_module_gate(&client, &b.m, true);    /* opening an open gate changes nothing */
    iotc_module_gate(&client, &a.m, false);
    TEST_ASSERT_EQUAL_INT(IOTC_E_GATED, iotc_publish(&client, &msg, NULL));
}

static void test_a_publish_queued_before_the_gate_closed_fails_in_its_turn(void)
{
    uint32_t id = 0;

    connected_with_modules();
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, &id));
    iotc_module_gate(&client, &a.m, false);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(id, last_event(IOTC_EV_PUBLISHED)->u.published.id);
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_FAILED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT8(0, client.qos1_reserved);
}

static void test_every_connection_can_start_gated(void)
{
    connected_with_modules();
    a.close_on_disconnect = true;   /* as registration does */
    lose();
    reconnect(false);
    TEST_ASSERT_EQUAL_INT(IOTC_E_GATED, iotc_publish(&client, &msg, NULL));
}

/* --- Modules' publishes ---------------------------------------------------------------- */

static void test_a_modules_publish_passes_the_gate(void)
{
    uint32_t id = 0;
    fake_publish_t p;

    connected_with_modules();
    iotc_module_gate(&client, &a.m, false);
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_publish(&client, &a.m, &msg, &id));
    TEST_ASSERT_NOT_EQUAL(0, id);
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_EQUAL_STRING(msg.topic, p.topic);
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(id, last_event(IOTC_EV_PUBLISHED)->u.published.id);
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_ACKNOWLEDGED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
}

static void test_a_modules_publish_is_checked_as_the_applications(void)
{
    iotc_msg_t bad = msg;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    init_mod(&a, 'a');
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_module_publish(&client, &a.m, &msg, NULL));
    bad.topic = "d2c/+";
    bad.topic_len = 5;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_publish(&client, &a.m, &bad, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_publish(&client, &a.m, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_publish(&client, NULL, &msg, NULL));
}

static void test_a_modules_publish_without_room_fails_and_gives_its_place_back(void)
{
    static const uint8_t big[200];
    iotc_msg_t m = msg;

    connected_with_modules();
    msg.qos = 1;
    for (unsigned int i = 0; i < IOTC_QOS1_SLOTS; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    }
    TEST_ASSERT_EQUAL_INT(IOTC_E_FULL, iotc_module_publish(&client, &a.m, &msg, NULL));   /* no QoS 1 place */
    (void)settle();
    fake_broker_puback(&pal, sent_publish().packet_id, 0, NULL);
    (void)settle();

    pal.send_blocked = true;
    while (iotc_transport_tx_room(&client.net) >= 64U) {   /* fill the send queue */
        msg.qos = 0;
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
        (void)settle();
    }
    m.qos = 1;
    m.payload = big;
    m.payload_len = sizeof(big);
    TEST_ASSERT_EQUAL_INT(IOTC_E_FULL, iotc_module_publish(&client, &a.m, &m, NULL));   /* no room */
    TEST_ASSERT_EQUAL_UINT8(IOTC_QOS1_SLOTS - 1U, client.qos1_reserved);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_modules_are_attached_before_the_first_step_and_once);
    RUN_TEST(test_modules_hear_of_a_connection_first_and_in_order);
    RUN_TEST(test_modules_see_every_event_before_the_application);
    RUN_TEST(test_modules_hear_of_a_lost_connection_once);
    RUN_TEST(test_a_modules_deadline_is_the_loops);
    RUN_TEST(test_a_closed_gate_fails_the_applications_publishes_at_once);
    RUN_TEST(test_the_gate_opens_when_every_module_that_closed_it_opens_it);
    RUN_TEST(test_a_publish_queued_before_the_gate_closed_fails_in_its_turn);
    RUN_TEST(test_every_connection_can_start_gated);
    RUN_TEST(test_a_modules_publish_passes_the_gate);
    RUN_TEST(test_a_modules_publish_is_checked_as_the_applications);
    RUN_TEST(test_a_modules_publish_without_room_fails_and_gives_its_place_back);
    return UNITY_END();
}
