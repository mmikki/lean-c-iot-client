/*
 * The forwarder's local leg (src/fwd/local_leg.c) under libFuzzer (SEC-1).
 * The input is what the broker sends, cut into reads; three bytes before
 * each read steer the forwarder: what it acknowledges, publishes, sends
 * and closes, and how time passes.
 *
 *   input: { cut, ops, step, bytes[cut] }...
 *
 * Beyond the sanitizers, it checks that the leg's QoS 1 down publishes in
 * flight are the ones the forwarder would track, from the leg's callbacks
 * alone. The sanitizers check the bounds of the properties it reads (FWD-13).
 * Every other publish down carries properties: a content type whose length
 * goes round from none to one byte over IOTC_CONTENT_TYPE_MAX, UTF-8, and
 * an expiry.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "local_leg.h"

#define OUT_MAX 8U

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

enum {
    OP_ACK_OLDEST = 1,
    OP_ACK_NEWEST = 2,
    OP_PUBLISH_1 = 4,
    OP_PUBLISH_0 = 8,
    OP_RETAIN = 16,
    OP_DISCONNECT = 32,
    OP_SEND_HALF = 64,
    OP_CLOSE = 128
};

static iotc_leg_t leg;
static uint8_t rx[512];
static uint8_t tx[1024];
static uint16_t out_ids[OUT_MAX];
static uint16_t up_ids[64];
static unsigned int n_up;
static uint16_t down[OUT_MAX];   /* the forwarder's view: in flight, oldest first */
static unsigned int n_down, n_resent, n_published;
static char content_type[IOTC_CONTENT_TYPE_MAX + 1U];
static volatile uint8_t sink;

static void check(int ok)
{
    if (!ok) {
        __builtin_trap();
    }
}

static void on_message(void *ctx, const iotc_leg_msg_t *m)
{
    (void)ctx;
    for (size_t i = 0; i < m->topic_len; i++) {   /* the sanitizers check the bounds */
        sink ^= (uint8_t)m->topic[i];
    }
    for (size_t i = 0; i < m->payload_len; i++) {
        sink ^= m->payload[i];
    }
    if (m->props != NULL) {
        /* As read: the forwarder applies the limits (keep_props()) */
        check(m->props->content_type_len == 0U || m->props->content_type != NULL);
        for (size_t i = 0; i < m->props->content_type_len; i++) {
            sink ^= (uint8_t)m->props->content_type[i];
        }
    }
    check(m->qos <= 1U && (m->qos == 1U) == (m->packet_id != 0U));
    if (m->qos == 1U && n_up < 64U) {
        up_ids[n_up++] = m->packet_id;
    }
}

static void on_session(void *ctx, bool session_present)
{
    (void)ctx;
    n_up = 0;
    if (!session_present) {
        n_down = 0;   /* publish them again as new: here, just forget them */
    }
    n_resent = 0;
}

static void on_puback(void *ctx, uint16_t packet_id, uint8_t reason)
{
    unsigned int i = 0;

    (void)ctx;
    (void)reason;
    while (i < n_down && down[i] != packet_id) {
        i++;
    }
    check(i < n_down && i < n_resent);
    memmove(&down[i], &down[i + 1U], (n_down - i - 1U) * sizeof(down[0]));
    n_down--;
    n_resent--;
}

static void publish(uint8_t ops, uint32_t now)
{
    static const uint8_t payload[] = { 1, 2, 3 };
    iotc_leg_msg_t m;
    iotc_props_t props;
    uint16_t id = 0;

    memset(&m, 0, sizeof(m));
    memset(&props, 0, sizeof(props));
    n_published++;
    if ((n_published & 1U) != 0U) {
        props.content_type = content_type;
        props.content_type_len = (uint16_t)((n_published / 2U) % (IOTC_CONTENT_TYPE_MAX + 2U));
        props.payload_format = 1;
        props.expiry_s = n_published;
        m.props = &props;
    }
    m.topic = "cloud/in/a";
    m.topic_len = 10;
    m.payload = payload;
    m.payload_len = sizeof(payload);
    m.retain = (ops & OP_RETAIN) != 0U;
    if ((ops & OP_PUBLISH_1) != 0U) {
        m.qos = 1;
        m.dup = n_resent < n_down;
        m.packet_id = m.dup ? down[n_resent] : 0U;
        if (iotc_leg_publish(&leg, &m, &id, now) == IOTC_LEG_OK) {
            check(id != 0U);
            if (m.dup) {
                check(id == down[n_resent]);
            } else {
                check(n_down < OUT_MAX);
                down[n_down++] = id;
            }
            n_resent++;
        }
    }
    if ((ops & OP_PUBLISH_0) != 0U) {
        m.qos = 0;
        m.dup = false;
        m.packet_id = 0;
        (void)iotc_leg_publish(&leg, &m, &id, now);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    iotc_leg_config_t c;
    uint32_t now = 0;
    uint32_t next = 0;
    size_t i = 0;

    memset(&c, 0, sizeof(c));
    c.client_id = "iotc-forwarder";
    c.filter = "cloud/out/#";
    c.session_expiry_s = 3600;
    c.keep_alive_s = 5;
    c.receive_max = 8;
    c.out_max = OUT_MAX;
    c.rx = rx;
    c.rx_size = sizeof(rx);
    c.tx = tx;
    c.tx_size = sizeof(tx);
    c.out_ids = out_ids;
    c.on_message = on_message;
    c.on_session = on_session;
    c.on_puback = on_puback;
    check(iotc_leg_init(&leg, &c) == IOTC_LEG_OK);
    memset(content_type, 'a', sizeof(content_type));
    n_published = 0;
    n_up = 0;
    n_down = 0;
    n_resent = 0;
    while (i + 3U <= size) {
        size_t cut = data[i];
        size_t room;
        size_t txn;
        uint8_t ops = data[i + 1U];
        uint8_t step = data[i + 2U];
        uint8_t *p;

        i += 3U;
        if (cut > size - i) {
            cut = size - i;
        }
        if (leg.state == IOTC_FWD_LOCAL_IDLE) {
            n_up = 0;
            n_resent = 0;
            (void)iotc_leg_open(&leg, now);
        }
        p = iotc_leg_rx_space(&leg, &room);
        if (cut > room) {
            cut = room;
        }
        memcpy(p, &data[i], cut);
        i += cut;
        (void)iotc_leg_received(&leg, cut, now);
        if ((ops & OP_ACK_OLDEST) != 0U && n_up != 0U) {
            (void)iotc_leg_ack(&leg, up_ids[0], now);
            memmove(&up_ids[0], &up_ids[1], (n_up - 1U) * sizeof(up_ids[0]));
            n_up--;
        }
        if ((ops & OP_ACK_NEWEST) != 0U && n_up != 0U) {
            (void)iotc_leg_ack(&leg, up_ids[--n_up], now);
        }
        publish(ops, now);
        if ((ops & OP_DISCONNECT) != 0U) {
            (void)iotc_leg_disconnect(&leg);
        }
        now += (uint32_t)step * 100U;
        (void)iotc_leg_tick(&leg, now, &next);
        (void)iotc_leg_tx(&leg, &txn);
        iotc_leg_sent(&leg, (ops & OP_SEND_HALF) != 0U ? txn / 2U : txn);
        if ((ops & OP_CLOSE) != 0U) {
            iotc_leg_close(&leg, IOTC_FWD_LOCAL_WHY_SOCKET);
        }
        check(leg.n_out == n_down && leg.n_sent <= leg.n_out);
    }
    return 0;
}
