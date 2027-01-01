/*
 * A message too large for the client's buffer (MQTT-8) under libFuzzer
 * (SEC-1): the client drops it as its bytes pass, and reads its packet ID
 * from them for the PUBACK (src/core/mqtt_conn.c). The client runs whole,
 * over the unit tests' fake PAL and broker, connected and subscribed. The
 * input is a run of PUBLISH packets, each too large, each
 *
 *   flags (1 byte), pieces (1), more (2, big-endian), len (1), start (len)
 *
 * flags' low four bits are the packet's: DUP, QoS, also 2 and 3, which a
 * server mustn't send, and RETAIN. The packet arrives `pieces` bytes at a
 * time, 0 for all at once. After its length it has BASE + more % MORE bytes:
 * `start`, with the topic's length first, and then 'x'. Seeds: seeds_drop.py.
 *
 * Beyond the sanitizers, it checks that a QoS 1 message with a whole packet
 * ID is acknowledged by that ID, and that nothing else is; and that the small
 * message after each arrives: not a byte too many or too few is dropped.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fake_broker.h"
#include "fake_pal.h"
#include "iotc/iotc.h"
#include "transport.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define BASE ((size_t)IOTC_MQTT_BUFFER)   /* with its type and length, over the buffer */
#define MORE 1500U
#define SMALL_ID 0x0102U

static void fail(int line)
{
    fprintf(stderr, "fuzz_drop.c:%d: a promise broken\n", line);
    __builtin_trap();
}
#define check(ok) ((ok) ? (void)0 : fail(__LINE__))

static iotc_pal_t pal;
static iotc_t client;
static iotc_config_t cfg;
static iotc_sub_t sub;
static unsigned int received;

static void on_message(void *ctx, const iotc_rx_msg_t *msg)
{
    (void)ctx;
    check(msg->topic_len == 9U && memcmp(msg->topic, "c2d/small", 9) == 0 && msg->payload_len == 2U);
    received++;
}

static void settle(void)
{
    for (int i = 0; i < 5000; i++) {   /* a packet a byte at a time */
        size_t read = pal.rx_pos;
        unsigned int wakes = pal.wakes;
        uint32_t next = 0;

        check(iotc_step(&client, pal.now_ms, &next) == IOTC_OK);
        if (next != pal.now_ms && pal.wakes == wakes && pal.rx_pos == read) {
            return;
        }
    }
    check(0);   /* never settles */
}

/* The sockets' buffers start again, as the fake's only grow. */
static void read_all(void)
{
    check(pal.rx_pos == pal.rx_len);
    pal.tx_len = pal.rx_pos = pal.rx_len = 0;
}

static void start(void)
{
    fake_packet_t k;
    size_t pos = 0;
    uint16_t id = 0;
    char filter[16];
    uint8_t options = 0;

    fake_pal_init(&pal);
    pal.now_ms = 1000;
    pal.resolved.family = 4;
    memset(&cfg, 0, sizeof(cfg));
    cfg.host = "broker.test";
    cfg.port = 8883;
    cfg.client_id = "SX100-000300";
    cfg.keep_alive_s = 3600;
    cfg.clean_session = true;
    iotc_transport_plain_tls_version = 0x0304U;
    check(iotc_init(&client, &cfg, &pal) == IOTC_OK);
    check(iotc_connect(&client) == IOTC_OK);
    pal.resolve_result = 0;
    pal.connect_result = 0;
    settle();
    fake_broker_connack(&pal, false, 0, 0);
    settle();
    read_all();
    memset(&sub, 0, sizeof(sub));
    sub.filter = "c2d/#";
    sub.qos = 1;
    sub.on_message = on_message;
    check(iotc_subscribe(&client, &sub) == IOTC_OK);
    settle();
    check(fake_broker_next(&pal, &pos, &k) && fake_broker_parse_sub(&k, &id, filter, sizeof(filter), &options));
    fake_broker_suback(&pal, id, 1, NULL);
    settle();
    read_all();
    received = 0;
}

/* The next packet the client sent is the PUBACK of id, with this code. */
static void acknowledged(size_t *pos, uint16_t id, uint8_t code)
{
    fake_packet_t k;
    uint16_t got = 0;

    check(fake_broker_next(&pal, pos, &k) && fake_broker_parse_puback(&k, &got) && got == id);
#if IOTC_MQTT_V311
    (void)code;
    check(k.len == 2U);
#else
    check((k.len > 2U ? k.body[2] : 0U) == code);
#endif
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static uint8_t packet[3U + BASE + MORE];
    size_t at = 0;

    if (size > 1024U) {
        return 0;
    }
    start();
    for (unsigned int n = 1; size - at >= 5U; n++) {
        uint8_t flags = data[at] & 0x0FU;
        size_t len = BASE + ((size_t)data[at + 2U] << 8 | data[at + 3U]) % MORE;
        size_t given = data[at + 4U];
        size_t topic, pos = 0;
        uint16_t id = 0;
        uint8_t *body = &packet[3];

        pal.recv_room = data[at + 1U];
        at += 5U;
        given = given < size - at ? given : size - at;
        packet[0] = 0x30U | flags;
        packet[1] = (uint8_t)(len & 0x7FU) | 0x80U;   /* two bytes of length: 128 to 16,383 */
        packet[2] = (uint8_t)(len >> 7);
        memset(body, 'x', len);
        memcpy(body, &data[at], given);
        at += given;
        topic = (size_t)body[0] << 8 | body[1];
        if ((flags & 6U) == 2U && topic + 4U <= len) {
            id = (uint16_t)(body[topic + 2U] << 8 | body[topic + 3U]);
        }

        fake_pal_server_sends(&pal, packet, 3U + len);
        fake_broker_publish(&pal, "c2d/small", "{}", 2, 1, SMALL_ID);
        settle();
        check(iotc_state(&client) == IOTC_CONNECTED);
        if (id != 0U) {
            acknowledged(&pos, id, 0x83U);
        }
        acknowledged(&pos, SMALL_ID, 0U);
        check(pos == pal.tx_len && received == n);
        read_all();
    }
    return 0;
}
