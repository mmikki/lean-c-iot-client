/*
 * coreMQTT's settings for the strict event loop (EVT-2): PoC-2's and the
 * spike's, unchanged.
 *
 * coreMQTT has three loops that poll the transport until a time runs out.
 * None of them may wait here:
 * - MQTT_SEND_TIMEOUT_MS: sendBuffer() and sendMessageVector() call send
 *   again while it returns 0, until this time has passed. The transport
 *   never returns 0 (src/core/transport.h), and coreMQTT's clock is the
 *   step's time, so this loop never repeats. It must not be 0:
 *   sendBuffer() checks the time even after a complete send, and with 0
 *   logs "Timed out" after every packet, although the send succeeded.
 * - MQTT_RECV_POLLING_TIMEOUT_MS: recvExact(), used when CONNACK is read
 *   and when a packet larger than the buffer is discarded, calls recv again
 *   while it returns 0.
 * - MQTT_MAX_CONNACK_RECEIVE_RETRY_COUNT: MQTT_Connect() with a timeout of
 *   0 tries this many more times to read CONNACK. Here CONNACK is always
 *   complete before MQTT_Connect() runs (src/core/mqtt_conn.c).
 *
 * coreMQTT's own log macros stay empty: the core logs events instead
 * (LOG-2), from the statuses coreMQTT returns.
 *
 * Every file that includes core_mqtt.h, including the application's through
 * iotc.h, sees this file: CMake puts its directory on coreMQTT's public
 * include path.
 */
#ifndef CORE_MQTT_CONFIG_H
#define CORE_MQTT_CONFIG_H

#define MQTT_SEND_TIMEOUT_MS 1U
#define MQTT_RECV_POLLING_TIMEOUT_MS 0U
#define MQTT_MAX_CONNACK_RECEIVE_RETRY_COUNT 0U

#endif /* CORE_MQTT_CONFIG_H */
