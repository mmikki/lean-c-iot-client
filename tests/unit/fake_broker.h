/*
 * A broker's side of MQTT 5 for unit tests, on the fake PAL's socket: it
 * writes the packets a broker sends into the socket's receive side, and
 * reads what the client sent from its send side. coreMQTT has serializers
 * for a client's packets only, so the broker's are written here, byte by
 * byte from the MQTT 5 specification, which also keeps the tests
 * independent of the code they test.
 */
#ifndef FAKE_BROKER_H
#define FAKE_BROKER_H

#include "fake_pal.h"

/* MQTT 5 CONNACK reason codes the tests use (MQTT 5, 3.2.2.2). */
enum {
    FAKE_RC_SUCCESS = 0x00,
    FAKE_RC_NOT_AUTHORIZED = 0x87,
    FAKE_RC_SERVER_UNAVAILABLE = 0x88
};

/* Encode a CONNACK into buf, with the server's Maximum Packet Size if
 * max_packet isn't 0. Returns its length. */
size_t fake_broker_connack_bytes(uint8_t *buf, size_t cap, bool session_present, uint8_t reason_code,
                                 uint32_t max_packet);
/* The broker sends a CONNACK. */
void fake_broker_connack(iotc_pal_t *p, bool session_present, uint8_t reason_code, uint32_t max_packet);

/* The client's CONNECT, as the broker reads it. */
typedef struct {
    uint8_t version;
    bool clean_start;
    uint16_t keep_alive_s;
    char client_id[128];
    bool has_session_expiry;
    uint32_t session_expiry_s;
    uint32_t max_packet;            /* 0: not sent */
    bool request_problem_info;      /* as MQTT 5 reads it: 1 when not sent */
    size_t len;                     /* the whole packet */
} fake_connect_t;

/* Parse the CONNECT at the start of what the client sent. false if there is
 * none, or it doesn't parse. */
bool fake_broker_read_connect(const iotc_pal_t *p, fake_connect_t *out);

#endif /* FAKE_BROKER_H */
