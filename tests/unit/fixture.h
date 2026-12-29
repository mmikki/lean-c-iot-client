/* The connected client fixture shared by the core's tests (fixture.c). */
#ifndef FIXTURE_H
#define FIXTURE_H

#include "core.h"
#include "fake_broker.h"
#include "fake_pal.h"
#include "unity.h"

#define MAX_EVENTS 64
#define MAX_RX 16

typedef struct {
    void *ctx;
    char topic[64];
    char payload[64];
    uint8_t qos;
    bool has_props;         /* MQTT 5's, copied (FWD-13) */
    char content_type[80];
    uint8_t payload_format;
    uint32_t expiry_s;
} fixture_rx_t;

extern uint32_t start_ms;           /* the clock at setUp(); the wrap tests move it */
extern iotc_publish_limit_t start_limit;    /* cfg.limit at setUp(): the defaults, unless a program sets it */
extern iotc_pal_t pal;
extern iotc_t client;
extern iotc_config_t cfg;
extern iotc_event_t events[MAX_EVENTS];
extern unsigned int n_events;
extern size_t sent_pos;             /* how far the tests have read what the client sent */
extern fixture_rx_t rx[MAX_RX];     /* received messages, copied */
extern unsigned int n_rx;
extern bool republish;              /* publish msg again from each IOTC_EV_PUBLISHED */
extern const uint8_t payload[11];
extern iotc_msg_t msg;              /* a QoS 0 publish of payload */
extern void (*after_init)(void);    /* connect_with() calls it before the first step */

void on_message(void *ctx, const iotc_rx_msg_t *m);
void on_event(void *ctx, const iotc_event_t *e);

/* One step at the fake clock's time; returns the next deadline. */
uint32_t step(void);
/* Step until the client has nothing more to do now, a wake (pal_wake)
 * being something to do, as on the PALs. */
uint32_t settle(void);
/* Connect, with connack() as the broker's answer; CONNECT read, events cleared. */
void connect_with(void (*connack)(void));
void plain_connack(void);
void connected(void);
/* Connected to a server whose CONNACK has these MQTT 5 properties, n bytes
 * as encoded: its limits (fake_broker_connack_props()). */
void connected_with_limits(const uint8_t *props, size_t n);

/* What the client sent, in order. */
fake_packet_t sent(void);
bool nothing_more_sent(void);
fake_publish_t sent_publish(void);
uint16_t sent_sub(uint8_t type, const char *filter);

const iotc_event_t *last_event(iotc_event_type_t type);
unsigned int count_events(iotc_event_type_t type);

/* The refused delay's limit after n refusals in a row (CONN-10), and
 * whether a delay is within its jitter: from half the limit to the limit. */
uint32_t refused_limit(unsigned int n);
void assert_refused_delay(uint32_t delay, unsigned int n);

/* The server closes the connection: the client backs off. */
void lose(void);
/* After the backoff, connect again: CONNACK with session_present, and the
 * server's Maximum Packet Size if max_packet isn't 0. */
void reconnect_max(bool session_present, uint32_t max_packet);
void reconnect(bool session_present);
/* The same, the CONNACK with the server's limits (connected_with_limits()). */
void reconnect_with_limits(bool session_present, const uint8_t *props, size_t n);

iotc_sub_t sub_on(const char *filter, uint8_t qos);
/* Subscribed, with SUBACK granting the subscription's QoS. */
void subscribed(iotc_sub_t *s);
/* Tell module m that subscription s failed in the client, for why: a
 * reason no test server can bring about, as the modules check first. */
void sub_failed_in_client(iotc_module_t *m, iotc_sub_t *s, iotc_fail_t why);

#endif /* FIXTURE_H */
