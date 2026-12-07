/*
 * PoC-2: CONNECT and CONNACK as steps of the state machine (architecture,
 * D-14), with coreMQTT 2.3.1's public API only.
 *
 * MQTT_Connect() sends CONNECT and then waits for CONNACK. Its other work
 * we want to keep: on a resumed session it resends PUBRELs, on a new one
 * it clears the records of unacknowledged messages, and it marks the
 * context as connected and starts the keep-alive. So the connect is split:
 *
 * 1. mqtt_conn_start() sends CONNECT, made by coreMQTT's serializer.
 * 2. mqtt_conn_read() reads CONNACK's four bytes as they arrive, over as
 *    many steps as it takes.
 * 3. mqtt_conn_finish() calls MQTT_Connect() with the transport in replay
 *    mode (transport.h): the CONNECT it sends again is discarded, and the
 *    CONNACK it reads is the one already received. It returns at once.
 *
 * MQTT 3.1.1's CONNACK is always four bytes, and the broker may send other
 * packets right behind it, so step 2 reads no further than those four.
 */
#ifndef POC_MQTT_CONN_H
#define POC_MQTT_CONN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core_mqtt.h"
#include "transport.h"

/* The largest CONNECT we send: client ID up to 64 bytes, no will, no user. */
#define MQTT_CONN_MAX_CONNECT 96

typedef struct {
    uint8_t connack[4];
    size_t connack_len;
    size_t connect_len;
} mqtt_conn_t;

/* Send CONNECT. Returns MQTTSuccess, or the error. */
MQTTStatus_t mqtt_conn_start(mqtt_conn_t *c, NetworkContext_t *n, const MQTTConnectInfo_t *info);

/* Read what has arrived of CONNACK. Returns MQTTSuccess when all four bytes
 * are in, MQTTNeedMoreBytes if not yet, or MQTTRecvFailed / MQTTBadResponse. */
MQTTStatus_t mqtt_conn_read(mqtt_conn_t *c, NetworkContext_t *n);

/* Let coreMQTT take the CONNACK. Returns MQTT_Connect()'s status:
 * MQTTSuccess, MQTTServerRefused, or another error. */
MQTTStatus_t mqtt_conn_finish(mqtt_conn_t *c, MQTTContext_t *ctx, NetworkContext_t *n,
                              const MQTTConnectInfo_t *info, bool *session_present);

#endif /* POC_MQTT_CONN_H */
