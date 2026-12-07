/*
 * PoC-2: CONNECT and CONNACK as steps of the state machine (architecture,
 * D-14), with coreMQTT's public API only. Works with coreMQTT 5.0.2 (MQTT 5,
 * POC_MQTT5) and 2.3.1 (MQTT 3.1.1).
 *
 * MQTT_Connect() sends CONNECT and then waits for CONNACK. Its other work
 * we want to keep: it reads the server's limits from CONNACK (MQTT 5),
 * clears the records of unacknowledged messages on a new session, marks
 * the context as connected and starts the keep-alive. So the connect is
 * split:
 *
 * 1. mqtt_conn_start() sends CONNECT, made by coreMQTT's serializer.
 * 2. mqtt_conn_read() reads CONNACK as it arrives, over as many steps as it
 *    takes, and no further than its end: the broker may send other packets
 *    right behind it.
 * 3. mqtt_conn_finish() calls MQTT_Connect() with the transport in replay
 *    mode (transport.h): the CONNECT it sends again is discarded, and the
 *    CONNACK it reads is the one already received. It returns at once.
 *
 * MQTT 3.1.1's CONNACK is always four bytes. MQTT 5's carries properties,
 * so its length is read from its header.
 */
#ifndef POC_MQTT_CONN_H
#define POC_MQTT_CONN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core_mqtt.h"
#include "transport.h"

#if POC_MQTT5
/* CONNECT: client ID up to 64 bytes, session expiry and maximum packet size. */
#define MQTT_CONN_MAX_CONNECT 112
/* CONNACK with the server's properties. A longer one is refused. */
#define MQTT_CONN_MAX_CONNACK 128
typedef MQTTPropBuilder_t mqtt_conn_props_t;
#else
#define MQTT_CONN_MAX_CONNECT 96
#define MQTT_CONN_MAX_CONNACK 4
typedef void mqtt_conn_props_t;
#endif

typedef struct {
    uint8_t connack[MQTT_CONN_MAX_CONNACK];
    size_t connack_len;      /* bytes read */
    size_t connack_total;    /* its whole length, once the header says; 0 before */
    size_t connect_len;
} mqtt_conn_t;

/* Send CONNECT. props: the CONNECT properties (MQTT 5), or NULL. Returns
 * MQTTSuccess, or the error. */
MQTTStatus_t mqtt_conn_start(mqtt_conn_t *c, NetworkContext_t *n, const MQTTConnectInfo_t *info,
                             mqtt_conn_props_t *props);

/* Read what has arrived of CONNACK. Returns MQTTSuccess when all of it is
 * in, MQTTNeedMoreBytes if not yet, or MQTTRecvFailed / MQTTBadResponse. */
MQTTStatus_t mqtt_conn_read(mqtt_conn_t *c, NetworkContext_t *n);

/* Let coreMQTT take the CONNACK, with the same info and props as
 * mqtt_conn_start(). Returns MQTT_Connect()'s status: MQTTSuccess,
 * MQTTServerRefused, or another error. */
MQTTStatus_t mqtt_conn_finish(mqtt_conn_t *c, MQTTContext_t *ctx, NetworkContext_t *n,
                              const MQTTConnectInfo_t *info, mqtt_conn_props_t *props,
                              bool *session_present);

/* The reason code in the CONNACK that was read (MQTT 5), or the return code
 * (3.1.1). */
uint8_t mqtt_conn_reason_code(const mqtt_conn_t *c);

/* Put coreMQTT back to "not connected" after the connection is lost,
 * without sending anything. coreMQTT 5 refuses MQTT_Connect() otherwise. */
void mqtt_conn_reset(MQTTContext_t *ctx, NetworkContext_t *n);

#endif /* POC_MQTT_CONN_H */
