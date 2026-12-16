/*
 * Registration (src/reg) and the simple configuration model
 * (src/cfg_simple) under libFuzzer (SEC-1): what the cloud sends them is
 * JSON from the network. The client runs whole, over the unit tests' fake
 * PAL and broker (tests/unit), connected, its subscriptions granted. The
 * input is a run of messages from the cloud, each
 *
 *   kind (1 byte), len (2 bytes, big-endian), payload (len bytes)
 *
 * kind & 3:  0 on the registration's acknowledgement topic; 1 on a
 * domain's configuration topic, the domain (kind >> 2) % 4 of telemetry,
 * debug, mqtt and one the device hasn't; 2 time passing, (kind >> 2)
 * seconds; 3 an acknowledgement as 0, with each "########" in it the
 * registration's request ID, so it can be the one awaited. Seeds:
 * seeds_reg.py.
 *
 * Beyond the sanitizers, it checks that each step succeeds, the client
 * settles, and every message it publishes is valid JSON.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fake_broker.h"
#include "fake_pal.h"
#include "iotc/iotc.h"
#include "iotc/iotc_cfg_simple.h"
#include "iotc/iotc_json.h"
#include "iotc/iotc_reg.h"
#include "transport.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define SERIAL "SX100-000300"
#define TOPIC_ACK "c2d/" SERIAL "/register/ack"
#define TOPIC_REGISTER "d2c/" SERIAL "/register"
#define PLACEHOLDER "########"

static void fail(int line)
{
    fprintf(stderr, "fuzz_reg.c:%d: a promise broken\n", line);
    __builtin_trap();
}
#define check(ok) ((ok) ? (void)0 : fail(__LINE__))

static iotc_pal_t pal;
static iotc_t client;
static iotc_config_t cfg;
static iotc_reg_t reg;
static iotc_reg_config_t rcfg;
static iotc_cfg_simple_t simple;
static iotc_cfg_simple_config_t scfg;
static char req[9];   /* the registration's request ID, once sent */

/* The application's domain: an interval of 1 to 3600 s, and a flag. */
static iotc_status_t check_telemetry(void *ctx, const iotc_json_t *settings, iotc_cfg_when_t *when,
                                     const char **reason)
{
    uint32_t interval = 0;
    bool on = false;
    (void)ctx;
    *when = IOTC_CFG_NOW;
    if (iotc_json_get_u32(settings, "interval_s", &interval) != IOTC_OK || interval == 0U || interval > 3600U) {
        *reason = "interval_s";
        return IOTC_E_ARG;
    }
    if (iotc_json_get_bool(settings, "on", &on) == IOTC_E_FORMAT) {
        *reason = "on";
        return IOTC_E_ARG;
    }
    return IOTC_OK;
}

static void apply_telemetry(void *ctx, const iotc_json_t *settings, const char *version)
{
    (void)ctx, (void)settings;
    check(version != NULL);
}

static const iotc_cfg_domain_t domains[] = {
    {"telemetry", check_telemetry, apply_telemetry, NULL, false},
};

/* The client steps until it waits, as the PALs' pal_wait() would let it:
 * a wake (pal_wake) is something to do. */
static void settle(void)
{
    for (int i = 0; i < 50; i++) {
        unsigned int wakes = pal.wakes;
        uint32_t next = 0;
        check(iotc_step(&client, pal.now_ms, &next) == IOTC_OK);
        if (next != pal.now_ms && pal.wakes == wakes) {
            return;
        }
    }
    check(0);   /* never settles */
}

/* The broker reads what the client sent: it grants each subscription and
 * acknowledges each QoS 1 publish; each publish is checked. Then the
 * socket's buffers start again, as the fake's only grow. */
static bool broker(void)
{
    size_t pos = 0;
    bool any = false;
    fake_packet_t k;

    while (fake_broker_next(&pal, &pos, &k)) {
        any = true;
        if ((k.type & 0xF0U) == 0x80U) {
            uint16_t id = 0;
            char filter[128];
            uint8_t options = 0;
            check(fake_broker_parse_sub(&k, &id, filter, sizeof filter, &options));
            fake_broker_suback(&pal, id, 0, NULL);
        } else if ((k.type & 0xF0U) == 0x30U) {
            static fake_publish_t p;
            iotc_json_t j;
            check(fake_broker_parse_publish(&k, &p));
            check(iotc_json_parse(&j, (const char *)p.payload, p.payload_len) == IOTC_OK);
            if (strcmp(p.topic, TOPIC_REGISTER) == 0) {
                const char *s = NULL;
                size_t n = 0;
                check(iotc_json_get_str(&j, "req", &s, &n) == IOTC_OK && n == 8U);
                memcpy(req, s, 8);
            }
            if (p.qos == 1U) {
                fake_broker_puback(&pal, p.packet_id, 0, NULL);
            }
        }
    }
    check(pos == pal.tx_len);   /* nothing cut short */
    pal.tx_len = 0;
    if (pal.rx_pos == pal.rx_len) {
        pal.rx_pos = pal.rx_len = 0;
    }
    return any;
}

/* Steps and answers until the client has nothing more to say. */
static void run(void)
{
    for (int i = 0; i < 10; i++) {
        settle();
        if (!broker()) {
            return;
        }
    }
}

static void start(void)
{
    fake_pal_init(&pal);
    pal.now_ms = 1000;
    pal.resolved.family = 4;
    memset(&cfg, 0, sizeof cfg);
    cfg.host = "broker.test";
    cfg.port = 8883;
    cfg.client_id = SERIAL;
    cfg.keep_alive_s = 3600;
    cfg.clean_session = true;
    cfg.backoff.base_ms = 1000;
    cfg.backoff.max_ms = 8000;
    iotc_transport_plain_tls_version = 0x0304U;
    memset(req, 0, sizeof req);
    check(iotc_init(&client, &cfg, &pal) == IOTC_OK);

    memset(&simple, 0, sizeof simple);
    memset(&scfg, 0, sizeof scfg);
    scfg.domains = domains;
    scfg.n_domains = 1;
    check(iotc_cfg_simple_init(&simple, &client, &scfg) == IOTC_OK);
    memset(&reg, 0, sizeof reg);
    memset(&rcfg, 0, sizeof rcfg);
    rcfg.model = iotc_cfg_simple_model(&simple);
    rcfg.ack_timeout_ms = 2000;
    check(iotc_reg_init(&reg, &client, &rcfg) == IOTC_OK);

    check(iotc_connect(&client) == IOTC_OK);
    pal.resolve_result = 0;
    pal.connect_result = 0;
    settle();
    fake_broker_connack(&pal, false, 0, 0);
    run();   /* the CONNECT read, the subscriptions granted, the registration sent */
    check(iotc_state(&client) == IOTC_CONNECTED);
}

/* An acknowledgement with each placeholder the request ID. */
static void ack_naming_req(const uint8_t *p, size_t len)
{
    static char buf[4096];
    size_t n = len < sizeof buf ? len : sizeof buf;
    memcpy(buf, p, n);
    for (size_t i = 0; i + 8U <= n; i++) {
        if (req[0] != '\0' && memcmp(buf + i, PLACEHOLDER, 8) == 0) {
            memcpy(buf + i, req, 8);
        }
    }
    fake_broker_publish(&pal, TOPIC_ACK, buf, n, 0, 0);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static const char *const names[] = {"telemetry", "debug", "mqtt", "other"};
    size_t at = 0;

    start();
    while (size - at >= 3) {
        uint8_t kind = data[at];
        size_t len = (size_t)data[at + 1] << 8 | data[at + 2];
        at += 3;
        len = len < size - at ? len : size - at;
        const uint8_t *p = data + at;
        at += len;
        if (len > 2048U) {
            continue;   /* within the fake socket, with room for the client's own */
        }
        switch (kind & 3U) {
        case 0:
            fake_broker_publish(&pal, TOPIC_ACK, p, len, 0, 0);
            break;
        case 1: {
            char topic[64];
            (void)snprintf(topic, sizeof topic, "c2d/%s/config/%s", SERIAL, names[(kind >> 2) % 4U]);
            fake_broker_publish(&pal, topic, p, len, 0, 0);
            break;
        }
        case 2:
            pal.now_ms += 1000U * (uint32_t)(kind >> 2);
            break;
        default:
            ack_naming_req(p, len);
            break;
        }
        run();
        if (iotc_state(&client) != IOTC_CONNECTED) {
            break;   /* a refusal or a broken packet closed it: nothing more reaches the modules */
        }
    }
    return 0;
}
