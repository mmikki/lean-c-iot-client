/*
 * PoC-3, option C: libFuzzer on the local leg (SEC-1). The input is what
 * the broker sends, cut into reads; a few of its bytes also steer when the
 * forwarder acknowledges and how time passes.
 *
 *   input: { cut, ack, step, bytes[cut] }...
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "local_leg.h"

static ll_t leg;
static uint16_t ids[64];
static unsigned int n_ids;
static volatile uint8_t sink;

static void on_message(void *ctx, const ll_msg_t *m)
{
    (void)ctx;
    /* Touch all of it: the sanitizers check the bounds. */
    for (size_t i = 0; i < m->topic_len; i++) {
        sink ^= (uint8_t)m->topic[i];
    }
    for (size_t i = 0; i < m->payload_len; i++) {
        sink ^= m->payload[i];
    }
    if (m->qos == 1U && n_ids < 64U) {
        ids[n_ids++] = m->packet_id;
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    ll_config_t c = { .client_id = "fwd", .filter = "cloud/out/#", .session_expiry_s = 3600,
                      .receive_max = 8, .keep_alive_s = 5, .on_message = on_message };
    uint32_t now = 0, next = 0;
    size_t i = 0;

    ll_init(&leg, &c);
    n_ids = 0;
    (void)ll_open(&leg, now);
    while (i + 3U <= size) {
        size_t cut = data[i], room, txn;
        uint8_t ack = data[i + 1U], step = data[i + 2U];
        uint8_t *p;

        i += 3U;
        if (cut > size - i) {
            cut = size - i;
        }
        if (leg.state == LL_IDLE) {
            n_ids = 0;
            (void)ll_open(&leg, now);
        }
        p = ll_rx_space(&leg, &room);
        if (cut > room) {
            cut = room;
        }
        memcpy(p, &data[i], cut);
        i += cut;
        (void)ll_received(&leg, cut, now);
        while ((ack & 1U) != 0U && n_ids != 0U) {
            (void)ll_ack(&leg, ids[--n_ids], now);
            ack >>= 1;
        }
        now += (uint32_t)step * 100U;
        (void)ll_tick(&leg, now, &next);
        (void)ll_tx(&leg, &txn);
        ll_sent(&leg, txn);
    }
    return 0;
}
