/* The module interface (CLOUD-4, REG-8; api-design.md, section 4.5): the
 * hooks, the gate on the application's publishes, and modules' own
 * publishes. */
#include <string.h>

#include "fixture.h"
#include "iotc/iotc_module.h"
#include "iotc/iotc_profile.h"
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
    bool open_in_step;          /* opens the gate in its next on_step */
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
    if (mod(m)->open_in_step) {
        mod(m)->open_in_step = false;
        iotc_module_gate(&client, m, true);
    }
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
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_GATED, last_event(IOTC_EV_PUBLISHED)->u.published.why);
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
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_publish(&client, &a.m, &msg, NULL));   /* the modules' own place */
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
    TEST_ASSERT_EQUAL_UINT8(IOTC_QOS1_PLACES - 1U, client.qos1_reserved);
}

/* --- Kept publishes and the gate (REG-8; architecture, R-16) -------------- */

/* Every place of the application's has a publish without its PUBACK, the
 * connection is lost, and on the next one module a holds the gate. */
static void kept_and_gated(uint16_t ids[IOTC_QOS1_SLOTS])
{
    cfg.clean_session = false;
    connected_with_modules();
    a.close_on_disconnect = true;
    msg.qos = 1;
    for (unsigned int i = 0; i < IOTC_QOS1_SLOTS; i++) {
        TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    }
    (void)settle();
    for (unsigned int i = 0; i < IOTC_QOS1_SLOTS; i++) {
        ids[i] = sent_publish().packet_id;
    }
    lose();
}

static void test_a_modules_publish_goes_while_the_applications_kept_ones_wait(void)
{
    uint16_t ids[IOTC_QOS1_SLOTS];
    uint32_t id = 0;
    fake_publish_t p;

    kept_and_gated(ids);
    reconnect(true);
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_publish(&client, &a.m, &msg, &id));
    (void)settle();
    p = sent_publish();
    TEST_ASSERT_FALSE(p.dup);
    TEST_ASSERT_TRUE(nothing_more_sent());
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(id, last_event(IOTC_EV_PUBLISHED)->u.published.id);
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_ACKNOWLEDGED, last_event(IOTC_EV_PUBLISHED)->u.published.result);

    iotc_module_gate(&client, &a.m, true);
    (void)settle();
    for (unsigned int i = 0; i < IOTC_QOS1_SLOTS; i++) {   /* all of them, in order */
        p = sent_publish();
        TEST_ASSERT_TRUE(p.dup);
        TEST_ASSERT_EQUAL_UINT16(ids[i], p.packet_id);
        fake_broker_puback(&pal, p.packet_id, 0, NULL);
    }
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());
    TEST_ASSERT_EQUAL_UINT8(0, client.qos1_reserved);
}

static void test_a_modules_kept_publish_doesnt_wait_for_the_gate(void)
{
    uint32_t id = 0;
    uint16_t module_packet;
    fake_publish_t p;

    cfg.clean_session = false;
    connected_with_modules();
    a.close_on_disconnect = true;
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));   /* the application's, before it */
    (void)settle();
    (void)sent_publish();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_publish(&client, &a.m, &msg, &id));
    (void)settle();
    module_packet = sent_publish().packet_id;
    lose();
    reconnect(true);
    p = sent_publish();
    TEST_ASSERT_TRUE(p.dup);
    TEST_ASSERT_EQUAL_UINT16(module_packet, p.packet_id);
    TEST_ASSERT_TRUE(nothing_more_sent());
}

/* The loop comes back at once for them, whoever opened the gate and when. */
static void test_kept_publishes_go_at_once_when_a_step_opens_the_gate(void)
{
    uint16_t ids[IOTC_QOS1_SLOTS];

    kept_and_gated(ids);
    reconnect(true);
    a.open_in_step = true;
    TEST_ASSERT_EQUAL_UINT32(pal.now_ms, step());
    TEST_ASSERT_TRUE(nothing_more_sent());   /* the modules' turn is after the session's */
    (void)step();
    TEST_ASSERT_EQUAL_UINT16(ids[0], sent_publish().packet_id);
}

#if !IOTC_MQTT_V311   /* MQTT 5 only: an expiry, and the server's limit */
static void test_a_kept_publish_that_runs_out_behind_the_gate_is_said_and_never_goes(void)
{
    static const iotc_props_t props = { .expiry_s = 60 };

    cfg.clean_session = false;
    connected_with_modules();
    a.close_on_disconnect = true;
    msg.qos = 1;
    msg.props = &props;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    (void)sent_publish();
    lose();
    reconnect(true);
    pal.now_ms += 30000U;
    (void)settle();
    TEST_ASSERT_EQUAL_UINT(0, count_events(IOTC_EV_PUBLISHED));
    pal.now_ms += 30000U;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_EXPIRED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
    TEST_ASSERT_EQUAL_UINT8(0, client.qos1_reserved);
    iotc_module_gate(&client, &a.m, true);
    (void)settle();
    while (!nothing_more_sent()) {   /* the keep-alive's */
        TEST_ASSERT_EQUAL_HEX8(0xC0, sent().type);
    }
}

/* What coreMQTT has a record for counts towards the server's Receive
 * Maximum: with one as small as the places taken, a module's waits too. */
static void test_a_small_receive_maximum_makes_a_modules_publish_wait_too(void)
{
    static const uint8_t limits[] = { 0x21, 0x00, IOTC_QOS1_SLOTS };
    uint16_t ids[IOTC_QOS1_SLOTS];

    kept_and_gated(ids);
    reconnect_with_limits(true, limits, sizeof(limits));
    TEST_ASSERT_EQUAL_INT(IOTC_E_FULL, iotc_module_publish(&client, &a.m, &msg, NULL));
    TEST_ASSERT_EQUAL_UINT8(IOTC_QOS1_SLOTS, client.qos1_reserved);
    TEST_ASSERT_TRUE(nothing_more_sent());
}
#endif

/* --- What a device tells about itself (HLT-5) ------------------------- */

static void test_a_device_may_tell_once_the_gate_is_open_or_held(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_FALSE(iotc_module_may_tell(&client));   /* not connected */
    connected_with_modules();
    TEST_ASSERT_TRUE(iotc_module_may_tell(&client));    /* nobody shut the gate */
    iotc_module_gate(&client, &a.m, false);
    TEST_ASSERT_FALSE(iotc_module_may_tell(&client));
    iotc_module_hold(&client, &a.m, true);
    TEST_ASSERT_TRUE(iotc_module_may_tell(&client));
    iotc_module_gate(&client, &b.m, false);             /* another, which doesn't hold it */
    TEST_ASSERT_FALSE(iotc_module_may_tell(&client));
    iotc_module_gate(&client, &b.m, true);
    iotc_module_hold(&client, &a.m, false);
    TEST_ASSERT_FALSE(iotc_module_may_tell(&client));
    iotc_module_gate(&client, &a.m, true);
    TEST_ASSERT_TRUE(iotc_module_may_tell(&client));
    lose();
    TEST_ASSERT_FALSE(iotc_module_may_tell(&client));
}

static void assert_traffic(uint32_t last, uint32_t ping)
{
    iotc_traffic_t t;

    iotc_module_traffic(&client, &t);
    TEST_ASSERT_EQUAL_UINT32(last, t.last_ms);
    TEST_ASSERT_EQUAL_UINT32(ping, t.ping_ms);
    TEST_ASSERT_EQUAL_UINT32(60000, t.keep_alive_ms);
}

static void test_a_module_knows_when_the_next_ping_goes(void)
{
    uint32_t t0;
    fake_publish_t p;

    connected_with_modules();
    t0 = pal.now_ms;
    assert_traffic(t0, t0 + 60000U);

    pal.now_ms = t0 + 20000U;   /* sent, and not answered: nothing received since t0 */
    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)settle();
    assert_traffic(t0 + 20000U, t0 + 60000U);

    p = sent_publish();
    pal.now_ms = t0 + 25000U;
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    assert_traffic(t0 + 25000U, t0 + 80000U);           /* since the last sent, the older of the two */

    pal.now_ms = t0 + 79999U;
    (void)settle();
    TEST_ASSERT_TRUE(nothing_more_sent());
    pal.now_ms = t0 + 80000U;                           /* and it goes just then */
    (void)settle();
    TEST_ASSERT_EQUAL_HEX8(0xC0, sent().type);
}

static void test_names_are_the_contracts(void)
{
    TEST_ASSERT_TRUE(iotc_module_name_ok("a"));
    TEST_ASSERT_TRUE(iotc_module_name_ok("fwd_stall2"));
    TEST_ASSERT_TRUE(iotc_module_name_ok("a2345678901234567890123456789012"));
    TEST_ASSERT_FALSE(iotc_module_name_ok("a23456789012345678901234567890123"));
    TEST_ASSERT_FALSE(iotc_module_name_ok(NULL));
    TEST_ASSERT_FALSE(iotc_module_name_ok(""));
    TEST_ASSERT_FALSE(iotc_module_name_ok("2a"));
    TEST_ASSERT_FALSE(iotc_module_name_ok("_a"));
    TEST_ASSERT_FALSE(iotc_module_name_ok("aB"));
    TEST_ASSERT_FALSE(iotc_module_name_ok("a-b"));
}

static uint32_t module_sends(void)
{
    uint32_t id = 0;

    msg.qos = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_publish(&client, &a.m, &msg, &id));
    (void)settle();
    (void)sent_publish();
    return id;
}

static void assert_given_up(uint32_t id)
{
    TEST_ASSERT_EQUAL_UINT32(id, last_event(IOTC_EV_PUBLISHED)->u.published.id);
    TEST_ASSERT_EQUAL_INT(IOTC_PUB_FAILED, last_event(IOTC_EV_PUBLISHED)->u.published.result);
    TEST_ASSERT_EQUAL_UINT8(IOTC_FAIL_DISCONNECTED, last_event(IOTC_EV_PUBLISHED)->u.published.why);
}

static void test_a_publish_given_up_doesnt_go_again(void)
{
    uint32_t id;
    uint32_t kept;
    fake_publish_t p;

    cfg.clean_session = false;
    connected_with_modules();
    id = module_sends();
    kept = module_sends();
    lose();
    TEST_ASSERT_EQUAL_UINT(0, count_events(IOTC_EV_PUBLISHED));
    iotc_module_give_up(&client, kept + 100U);   /* nobody's */
    TEST_ASSERT_EQUAL_UINT(0, count_events(IOTC_EV_PUBLISHED));
    iotc_module_give_up(&client, id);
    assert_given_up(id);
    TEST_ASSERT_EQUAL_UINT8(1, client.qos1_reserved);
    reconnect(true);
    p = sent_publish();                          /* the other alone */
    TEST_ASSERT_TRUE(p.dup);
    TEST_ASSERT_TRUE(nothing_more_sent());
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(kept, last_event(IOTC_EV_PUBLISHED)->u.published.id);
    TEST_ASSERT_EQUAL_UINT8(0, client.qos1_reserved);
    /* coreMQTT's record went too: every place works again. */
    for (unsigned int i = 0; i < IOTC_QOS1_SLOTS; i++) {
        (void)module_sends();
    }
}

/* The session lost, the publishes wait to go again as new, with packet IDs
 * of the old session. One may be another's in the new one. */
static void test_giving_up_one_that_waits_leaves_the_others_packet_id_alone(void)
{
    uint32_t first;
    uint32_t second;
    fake_publish_t p;

    cfg.clean_session = false;
    connected_with_modules();
    first = module_sends();
    second = module_sends();
    lose();
    reconnect(false);            /* a new session: both go as new, with new packet IDs */
    p = sent_publish();
    TEST_ASSERT_FALSE(p.dup);
    (void)sent_publish();
    lose();
    /* As if only the first had gone: the second waits, its old packet ID
     * the same as the first's new one. */
    for (unsigned int i = 0; i < IOTC_QOS1_SLOTS; i++) {
        iotc_slot_t *s = &client.slots[i];
        if (s->used && s->id == second) {
            (void)MQTT_CancelCallback(&client.mqtt, s->packet_id);
            s->packet_id = p.packet_id;
            s->send = true;
            s->dup = false;
        }
    }
    iotc_module_give_up(&client, second);
    assert_given_up(second);
    reconnect(true);
    p = sent_publish();
    TEST_ASSERT_TRUE_MESSAGE(p.dup, "the first's record is gone");
    fake_broker_puback(&pal, p.packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT32(first, last_event(IOTC_EV_PUBLISHED)->u.published.id);
}

/* --- For the client's own sections and domains (CFG-8, REG-10) ----------------- */

static void test_log_levels_at_run_time_filter_each_module(void)
{
    connected();
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_LEVEL, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_CORE));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_log_level(&client, IOTC_LOG_MODULE_CORE, IOTC_LOG_WARN));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_WARN, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_CORE));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_LEVEL, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_IDENTITY));

    pal.n_log = 0;
    lose();
    TEST_ASSERT_TRUE(fake_pal_find_log(&pal, "conn.failed") >= 0);   /* warn */
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log(&pal, "conn.state"));   /* info */

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_log_level(&client, 0, IOTC_LOG_LEVEL_OFF));   /* every module */
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_LEVEL_OFF, iotc_module_get_log_level(&client, IOTC_LOG_MODULE_IDENTITY));
    pal.n_log = 0;
    reconnect(false);
    TEST_ASSERT_EQUAL_UINT(0, pal.n_log);

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_log_level(&client, IOTC_LOG_MODULE_CORE, IOTC_LOG_INFO));
    pal.n_log = 0;
    lose();
    TEST_ASSERT_TRUE(fake_pal_find_log(&pal, "conn.state") >= 0);
}

static void test_log_levels_stay_within_the_build_and_the_known_range(void)
{
    connected();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_log_level(&client, IOTC_LOG_MODULE_CORE, IOTC_LOG_DEBUG));
    TEST_ASSERT_EQUAL_INT(IOTC_LOG_LEVEL < (int)IOTC_LOG_DEBUG ? IOTC_LOG_LEVEL : (int)IOTC_LOG_DEBUG,
                          iotc_module_get_log_level(&client, IOTC_LOG_MODULE_CORE));   /* what the build kept */
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_log_level(&client, IOTC_LOG_MODULE_SLOTS, IOTC_LOG_INFO));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_log_level(&client, IOTC_LOG_MODULE_CORE, IOTC_LOG_LEVEL_OFF - 1));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_log_level(&client, IOTC_LOG_MODULE_CORE, (int)IOTC_LOG_DEBUG + 1));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_log_level(NULL, IOTC_LOG_MODULE_CORE, IOTC_LOG_INFO));
}

/* After lose(): the next attempt, by hand, so its CONNECT can be read. */
static fake_connect_t next_connect(void)
{
    fake_connect_t k;

    pal.rx_closed = false;
    pal.tx_len = 0;
    sent_pos = 0;
    pal.now_ms = client.deadline_ms;
    (void)settle();
    TEST_ASSERT_EQUAL_INT(IOTC_MQTT_CONNECTING, iotc_state(&client));
    TEST_ASSERT_TRUE(fake_broker_read_connect(&pal, &k));
    return k;
}

static void test_mqtt_settings_take_effect_at_the_next_connection(void)
{
    iotc_mqtt_settings_t s;
    fake_connect_t k;

    connected();
    iotc_module_mqtt_settings(&client, &s);   /* iotc_init()'s, after its defaults */
    TEST_ASSERT_EQUAL_UINT16(60, s.keep_alive_s);
    TEST_ASSERT_EQUAL_UINT32(1000, s.backoff.base_ms);
    TEST_ASSERT_EQUAL_UINT32(8000, s.backoff.max_ms);
    TEST_ASSERT_EQUAL_UINT32(IOTC_BACKOFF_STABLE_MS, s.backoff.stable_ms);
    TEST_ASSERT_EQUAL_UINT32(IOTC_REFUSED_DELAY_MS, s.backoff.refused_ms);
    TEST_ASSERT_EQUAL_UINT32(IOTC_REFUSED_MAX_MS, s.backoff.refused_max_ms);

    s.keep_alive_s = 300;
    s.backoff.base_ms = 2000;
    s.backoff.max_ms = 300000;   /* minutes: past backoffAlgorithm's 16 bits */
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_set_mqtt(&client, &s));
    iotc_module_mqtt_settings(&client, &s);
    TEST_ASSERT_EQUAL_UINT16(300, s.keep_alive_s);
    TEST_ASSERT_EQUAL_UINT16(60, client.mqtt.keepAliveIntervalSec);   /* not on this connection */

    lose();
    k = next_connect();
    TEST_ASSERT_EQUAL_UINT16(300, k.keep_alive_s);
    fake_broker_connack(&pal, false, FAKE_RC_SUCCESS, 0);
    (void)settle();
    TEST_ASSERT_EQUAL_UINT16(300, client.mqtt.keepAliveIntervalSec);

    pal.n_log = 0;
    lose();   /* the backoff starts again from the new base */
    TEST_ASSERT_TRUE(fake_pal_log_field(&pal, fake_pal_find_log(&pal, "conn.failed"), "delay_ms")->v.u32 <= 2000U);
}

static void test_mqtt_settings_are_checked_whole(void)
{
    iotc_mqtt_settings_t good;
    iotc_mqtt_settings_t s;

    cfg.profile = iotc_profile_aws_iot();   /* keep-alive 30 to 1200 s */
    connected();
    iotc_module_mqtt_settings(&client, &good);
    s = good;
    s.keep_alive_s = 20;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_set_mqtt(&client, &s));
    s.keep_alive_s = 1300;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_set_mqtt(&client, &s));
    s = good;
    s.backoff.base_ms = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_set_mqtt(&client, &s));
    s = good;
    s.backoff.base_ms = s.backoff.max_ms + 1U;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_set_mqtt(&client, &s));
    s = good;
    s.backoff.max_ms = (uint32_t)INT32_MAX + 1U;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_set_mqtt(&client, &s));
    s = good;
    s.backoff.stable_ms = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_set_mqtt(&client, &s));
    s = good;
    s.backoff.refused_ms = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_set_mqtt(&client, &s));
    s = good;   /* CONN-10: the largest limit not under the first, nor over a day */
    s.backoff.refused_max_ms = s.backoff.refused_ms - 1U;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_set_mqtt(&client, &s));
    s = good;
    s.backoff.refused_max_ms = IOTC_REFUSED_CAP_MS + 1U;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_set_mqtt(&client, &s));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_set_mqtt(&client, NULL));

    iotc_module_mqtt_settings(&client, &s);   /* nothing was set */
    TEST_ASSERT_EQUAL_MEMORY(&good, &s, sizeof(s));
    TEST_ASSERT_FALSE(client.next_set);
}

static void test_the_connection_info_is_the_builds(void)
{
    iotc_conn_info_t info;

    connected();
    iotc_module_conn_info(&client, &info);
    TEST_ASSERT_EQUAL_UINT8(IOTC_MQTT_V311 ? 4 : 5, info.mqtt_version);
    TEST_ASSERT_EQUAL_UINT32(IOTC_MQTT_BUFFER, info.max_packet);
    TEST_ASSERT_EQUAL_UINT16(UINT16_MAX, info.server_receive_max);   /* the broker set none */
    TEST_ASSERT_EQUAL_UINT8(1, info.server_max_qos);                 /* nor limited anything else */
    TEST_ASSERT_TRUE(info.server_retain);
    TEST_ASSERT_TRUE(info.server_wildcards);
    lose();
    iotc_module_conn_info(&client, &info);
    TEST_ASSERT_EQUAL_UINT16(0, info.server_receive_max);   /* not connected */
    TEST_ASSERT_EQUAL_UINT16(0, info.tls_version);   /* the plain transport; test_tls.c has TLS's */
}

#if !IOTC_MQTT_V311   /* MQTT 5's CONNACK only */
static void test_the_connection_info_has_what_the_server_allows(void)
{
    static const uint8_t limits[] = {
        0x24, 0x00, 0x25, 0x00, 0x28, 0x00,   /* QoS 0; no retain, no wildcards */
        0x27, 0x00, 0x00, 0x00, 0x40,         /* 64-byte packets */
    };
    static const uint8_t body[60] = { 0 };
    iotc_conn_info_t info;
    iotc_msg_t m;
    uint32_t limit = 0;

    connected_with_limits(limits, sizeof(limits));
    iotc_module_conn_info(&client, &info);
    TEST_ASSERT_EQUAL_UINT8(0, info.server_max_qos);
    TEST_ASSERT_FALSE(info.server_retain);
    TEST_ASSERT_FALSE(info.server_wildcards);
    memset(&m, 0, sizeof(m));
    m.topic = "d2c/SX100-000300/t";
    m.topic_len = (uint16_t)strlen(m.topic);
    m.payload = body;
    m.payload_len = sizeof(body);
    TEST_ASSERT_TRUE(iotc_module_over_server(&client, &m, &limit));   /* fits the client, not the server */
    TEST_ASSERT_EQUAL_UINT32(64, limit);
    TEST_ASSERT_TRUE(iotc_module_over_server(&client, &m, NULL));
    m.payload_len = 8;
    TEST_ASSERT_FALSE(iotc_module_over_server(&client, &m, &limit));
    TEST_ASSERT_FALSE(iotc_module_over_server(&client, NULL, &limit));
    lose();
    iotc_module_conn_info(&client, &info);
    TEST_ASSERT_EQUAL_UINT8(1, info.server_max_qos);   /* not connected: everything the client uses */
    TEST_ASSERT_TRUE(info.server_retain);
    TEST_ASSERT_TRUE(info.server_wildcards);
    m.payload_len = sizeof(body);
    TEST_ASSERT_FALSE(iotc_module_over_server(&client, &m, &limit));   /* the limit isn't kept */
}
#endif

/* --- A module's own work ------------------------------------------------- */

static void test_a_subscription_is_held_from_its_suback_and_again_after_a_lost_session(void)
{
    iotc_sub_t s = sub_on("c2d/SX100-000300/cmd", 0);
    uint16_t packet_id;

    cfg.clean_session = false;   /* so a session can be kept, at the end */
    connected();
    TEST_ASSERT_FALSE(iotc_module_subscribed(&client, &s));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_subscribe(&client, &s));
    TEST_ASSERT_FALSE(iotc_module_subscribed(&client, &s));   /* queued */
    (void)settle();
    packet_id = sent_sub(0x80, s.filter);
    TEST_ASSERT_FALSE(iotc_module_subscribed(&client, &s));   /* in flight */
    fake_broker_suback(&pal, packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_TRUE(iotc_module_subscribed(&client, &s));

    lose();
    TEST_ASSERT_FALSE(iotc_module_subscribed(&client, &s));   /* not connected */
    reconnect(false);
    TEST_ASSERT_FALSE(iotc_module_subscribed(&client, &s));   /* made again, no SUBACK yet */
    packet_id = sent_sub(0x80, s.filter);
    fake_broker_suback(&pal, packet_id, 0, NULL);
    (void)settle();
    TEST_ASSERT_TRUE(iotc_module_subscribed(&client, &s));

    lose();
    reconnect(true);
    TEST_ASSERT_TRUE(iotc_module_subscribed(&client, &s));   /* the session kept it */
}

static void test_checks_before_connecting_are_iotc_publishs_but_for_the_state(void)
{
    static char big[IOTC_TX_QUEUE];
    iotc_msg_t m = msg;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_publish(&client, &m, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_module_check_publish(&client, &m));
    m.qos = 2;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_module_check_publish(&client, &m));
    m = msg;
    m.payload = (const uint8_t *)big;
    m.payload_len = sizeof(big);
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_module_check_publish(&client, &m));

    TEST_ASSERT_TRUE(iotc_module_topic_ok(&client, "d2c/a/b", 7, false));
    TEST_ASSERT_FALSE(iotc_module_topic_ok(&client, "d2c/+/b", 7, false));
    TEST_ASSERT_TRUE(iotc_module_topic_ok(&client, "d2c/+/b", 7, true));
    TEST_ASSERT_FALSE(iotc_module_topic_ok(&client, "d2c/#/b", 7, true));
}

/* CLOUD-2, FWD-18: AWS IoT Core's 100 a second per connection; none for
 * a generic server. */
static void test_the_profiles_publish_rate(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_UINT16(0, iotc_module_publish_rate(&client));
    cfg.profile = iotc_profile_aws_iot();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_UINT16(100, iotc_module_publish_rate(&client));
    TEST_ASSERT_EQUAL_UINT16(0, iotc_module_publish_rate(NULL));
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
    RUN_TEST(test_a_modules_publish_goes_while_the_applications_kept_ones_wait);
    RUN_TEST(test_a_modules_kept_publish_doesnt_wait_for_the_gate);
    RUN_TEST(test_kept_publishes_go_at_once_when_a_step_opens_the_gate);
#if !IOTC_MQTT_V311
    RUN_TEST(test_a_kept_publish_that_runs_out_behind_the_gate_is_said_and_never_goes);
    RUN_TEST(test_a_small_receive_maximum_makes_a_modules_publish_wait_too);
#endif
    RUN_TEST(test_a_device_may_tell_once_the_gate_is_open_or_held);
    RUN_TEST(test_a_module_knows_when_the_next_ping_goes);
    RUN_TEST(test_names_are_the_contracts);
    RUN_TEST(test_a_publish_given_up_doesnt_go_again);
    RUN_TEST(test_giving_up_one_that_waits_leaves_the_others_packet_id_alone);
    RUN_TEST(test_log_levels_at_run_time_filter_each_module);
    RUN_TEST(test_log_levels_stay_within_the_build_and_the_known_range);
    RUN_TEST(test_mqtt_settings_take_effect_at_the_next_connection);
    RUN_TEST(test_mqtt_settings_are_checked_whole);
    RUN_TEST(test_the_connection_info_is_the_builds);
#if !IOTC_MQTT_V311
    RUN_TEST(test_the_connection_info_has_what_the_server_allows);
#endif
    RUN_TEST(test_a_subscription_is_held_from_its_suback_and_again_after_a_lost_session);
    RUN_TEST(test_checks_before_connecting_are_iotc_publishs_but_for_the_state);
    RUN_TEST(test_the_profiles_publish_rate);
    return UNITY_END();
}
