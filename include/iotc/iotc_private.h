/*
 * lean-c-iot-client: the client's complete type, so the application can
 * allocate it, statically or on its own terms (api-design.md, section 12,
 * decision 1). Its size follows iotc_config.h (MEM-3).
 *
 * Everything here is private: the application uses only the functions in
 * iotc.h, and a field may change in any release. iotc.h includes this
 * file; nothing else should.
 */
#ifndef IOTC_PRIVATE_H
#define IOTC_PRIVATE_H

#include "iotc.h"

#include "backoff_algorithm.h"
#include "core_mqtt.h"
#include "iotc_pal.h"

/* The connect step's replay mode (src/core/mqtt_conn.c): MQTT_Connect()
 * reads a CONNACK already received, and its CONNECT is discarded. */
typedef struct {
    const uint8_t *rx;
    size_t rx_len, rx_pos;
    size_t tx_discard;          /* bytes sends still discard */
} iotc_replay_t;

/* The transport's state (src/core/transport.h). coreMQTT names it
 * NetworkContext_t. */
struct NetworkContext {
    iotc_pal_t *pal;
    bool open;                  /* a socket is open */
    bool failed;                /* every call fails until the next connect */
    int32_t error;              /* the last error, for the log */
    uint8_t tx[IOTC_TX_QUEUE];  /* whole MQTT packets, waiting for the socket */
    size_t tx_len;
    iotc_replay_t *replay;      /* set only while MQTT_Connect() runs */
};

/* MQTT 5's CONNACK, with the server's properties. A longer one is refused. */
#define IOTC_CONNACK_MAX 128

/* CONNECT and CONNACK as steps (D-14, src/core/mqtt_conn.c). */
typedef struct {
    uint8_t connack[IOTC_CONNACK_MAX];
    size_t connack_len;         /* bytes read */
    size_t connack_total;       /* its whole length, once the header says; 0 before */
    size_t connect_len;
} iotc_mqtt_conn_t;

struct iotc {
    iotc_pal_t *pal;
    iotc_config_t cfg;

    /* The connection (architecture, section 4.4). */
    iotc_conn_state_t state;
    iotc_reason_t reason;       /* why the state was entered */
    uint32_t now_ms;            /* the step's time */
    uint32_t entered_ms;        /* when the state was entered */
    uint32_t deadline_ms;       /* the state's time limit, or the backoff's end */
    bool more_work;             /* step again without waiting */
    bool connect_wanted;        /* from iotc_connect(), under the PAL's lock */
    iotc_addr_t address;
    BackoffAlgorithmContext_t backoff;

    /* coreMQTT and the transport under it. */
    struct NetworkContext net;
    MQTTContext_t mqtt;
    MQTTConnectInfo_t connect_info;
    MQTTPropBuilder_t connect_props;
    uint8_t connect_props_buf[16];  /* maximum packet size, problem information, session expiry */
    iotc_mqtt_conn_t conn;
    uint8_t buffer[IOTC_MQTT_BUFFER];
    MQTTPubAckInfo_t outgoing[IOTC_QOS1_SLOTS];
    MQTTPubAckInfo_t incoming[IOTC_QOS1_SLOTS];

    iotc_stats_t stats;
};

#endif /* IOTC_PRIVATE_H */
