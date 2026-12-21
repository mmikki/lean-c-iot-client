/*
 * A broker's side of MQTT 5, or of MQTT 3.1.1 in the IOTC_MQTT_V311 build,
 * for unit tests, on the fake PAL's socket: it writes the packets a broker sends into the socket's receive side, and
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

/* What differs in the IOTC_MQTT_V311 build: the protocol version; the
 * empty property list's byte, in a PUBLISH; a refused SUBSCRIBE's code;
 * and the largest packet the server takes without saying. */
#define FAKE_VERSION (IOTC_MQTT_V311 ? 4U : 5U)
#define FAKE_PROPS_LEN (IOTC_MQTT_V311 ? 0U : 1U)
#define FAKE_SUBACK_REFUSED(code) (IOTC_MQTT_V311 ? 0x80U : (code))
#define FAKE_NO_MAX_PACKET 268435460U

/* Encode a CONNACK into buf, with the server's Maximum Packet Size if
 * max_packet isn't 0. Returns its length. */
size_t fake_broker_connack_bytes(uint8_t *buf, size_t cap, bool session_present, uint8_t reason_code,
                                 uint32_t max_packet);
/* The broker sends a CONNACK. */
void fake_broker_connack(iotc_pal_t *p, bool session_present, uint8_t reason_code, uint32_t max_packet);

/* A CONNACK with the server's Receive Maximum (MQTT 5, 3.2.2.3.3). */
void fake_broker_connack_receive_max(iotc_pal_t *p, uint16_t receive_max);
/* A CONNACK with any of MQTT 5's properties (3.2.2.3), as encoded, n bytes
 * of them: the server's limits. MQTT 3.1.1 has none: a plain CONNACK. */
void fake_broker_connack_props(iotc_pal_t *p, bool session_present, const uint8_t *props, size_t n);

/* The broker's other packets. reason may be NULL: no Reason String. In
 * MQTT 3.1.1 there is none, PUBACK and UNSUBACK have no reason code, and
 * SUBACK's failure is 0x80; reason codes are given as MQTT 5's throughout. */
void fake_broker_puback(iotc_pal_t *p, uint16_t packet_id, uint8_t reason_code, const char *reason);
void fake_broker_suback(iotc_pal_t *p, uint16_t packet_id, uint8_t reason_code, const char *reason);
void fake_broker_unsuback(iotc_pal_t *p, uint16_t packet_id, uint8_t reason_code);
void fake_broker_publish(iotc_pal_t *p, const char *topic, const void *payload, size_t len, uint8_t qos,
                         uint16_t packet_id);
/* The same, with the RETAIN flag set, as a broker sends a retained
 * message to a new subscription. */
void fake_broker_publish_retained(iotc_pal_t *p, const char *topic, const void *payload, size_t len, uint8_t qos,
                                  uint16_t packet_id);
void fake_broker_pingresp(iotc_pal_t *p);
#if !IOTC_MQTT_V311   /* a server's DISCONNECT is MQTT 5's */
void fake_broker_disconnect(iotc_pal_t *p, uint8_t reason_code);
#endif
/* A PUBLISH's length on the wire, as fake_broker_publish() writes it. */
size_t fake_broker_publish_len(const char *topic, size_t len, uint8_t qos);
#if !IOTC_MQTT_V311
/* A PUBLISH with properties: content_type NULL, payload_format -1 and
 * expiry_s 0 send none of them; user_prop adds a User Property. */
void fake_broker_publish_props(iotc_pal_t *p, const char *topic, const void *payload, size_t len, uint8_t qos,
                               uint16_t packet_id, const char *content_type, int payload_format, uint32_t expiry_s,
                               bool user_prop);
#endif

/* A packet the client sent. */
typedef struct {
    uint8_t type;           /* the high four bits: 0x30 PUBLISH, 0x82 is 0x80 SUBSCRIBE, ... */
    uint8_t flags;          /* the low four bits */
    const uint8_t *body;    /* after the fixed header */
    size_t len;
} fake_packet_t;

/* The next packet the client sent, from *pos on, which moves past it. */
bool fake_broker_next(const iotc_pal_t *p, size_t *pos, fake_packet_t *out);

typedef struct {
    uint8_t qos;
    bool retain;
    bool dup;
    char topic[256];
    uint16_t packet_id;
    const uint8_t *payload;
    size_t payload_len;
    /* MQTT 5's properties (FWD-13): the three the client knows, as sent;
     * -1 or an empty string when it sent none. */
    int payload_format;
    int64_t expiry_s;
    char content_type[256];
    bool has_content_type;
} fake_publish_t;

bool fake_broker_parse_publish(const fake_packet_t *k, fake_publish_t *out);
/* SUBSCRIBE or UNSUBSCRIBE with one filter; options is 0 for UNSUBSCRIBE. */
bool fake_broker_parse_sub(const fake_packet_t *k, uint16_t *packet_id, char *filter, size_t cap,
                           uint8_t *options);
/* The packet ID of a PUBACK. */
bool fake_broker_parse_puback(const fake_packet_t *k, uint16_t *packet_id);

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
    bool has_will;                  /* MQTT-9 */
    uint8_t will_qos;
    bool will_retain;
    char will_topic[128];
    const uint8_t *will_payload;
    uint16_t will_payload_len;
    size_t len;                     /* the whole packet */
} fake_connect_t;

/* Parse the CONNECT at the start of what the client sent. false if there is
 * none, or it doesn't parse. */
bool fake_broker_read_connect(const iotc_pal_t *p, fake_connect_t *out);

#endif /* FAKE_BROKER_H */
