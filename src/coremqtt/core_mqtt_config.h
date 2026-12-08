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

/* coreMQTT sends PINGREQ when nothing was sent for the keep-alive or
 * PACKET_TX_TIMEOUT_MS, whichever is shorter, or when nothing was received
 * for PACKET_RX_TIMEOUT_MS. Its defaults, 30 s each, would ping every 30 s
 * whatever keep_alive_s says. Set to keep-alive's own maximum, the
 * keep-alive alone decides (CONN-2, CFG-8). The core pings itself when
 * nothing was received for the keep-alive, which it knows only at run time
 * (src/core/session.c; owner's decision, 2026-12-08). */
#define PACKET_TX_TIMEOUT_MS 65535000U
#define PACKET_RX_TIMEOUT_MS 65535000U

#endif /* CORE_MQTT_CONFIG_H */
