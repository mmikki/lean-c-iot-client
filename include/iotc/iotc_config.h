/*
 * lean-c-iot-client: build-time settings (MEM-3). Every buffer, queue and
 * table has a fixed size, set here. A product overrides them in its own
 * file, named by IOTC_CONFIG_FILE, or with -D on the command line.
 */
#ifndef IOTC_CONFIG_H
#define IOTC_CONFIG_H

#include <stdint.h>     /* UINTPTR_MAX, for IOTC_TLS_POOL */

#ifdef IOTC_CONFIG_FILE
#include IOTC_CONFIG_FILE
#endif

/* Publishes, subscribes and unsubscribes from other tasks waiting for the
 * loop (API-2). A call fails at once with IOTC_E_FULL when it is full. */
#ifndef IOTC_COMMAND_QUEUE_LEN
#define IOTC_COMMAND_QUEUE_LEN 8
#endif

/* The application's unacknowledged QoS 1 publishes (MQTT-5), those that wait
 * to be sent again among them. The modules' own have one place more. */
#ifndef IOTC_QOS1_SLOTS
#define IOTC_QOS1_SLOTS 4
#endif

/* coreMQTT's buffer: the largest packet the client can receive (MQTT-8).
 * Reported to the cloud as client.max_packet (REG-10). */
#ifndef IOTC_MQTT_BUFFER
#define IOTC_MQTT_BUFFER 1024
#endif

/* SUBSCRIBEs and UNSUBSCRIBEs waiting for their acknowledgement. */
#ifndef IOTC_SUB_IN_FLIGHT
#define IOTC_SUB_IN_FLIGHT 2
#endif

/* How long a PUBACK, SUBACK or UNSUBACK may take; then the connection is
 * taken as lost (CONN-4). */
#ifndef IOTC_ACK_TIMEOUT_MS
#define IOTC_ACK_TIMEOUT_MS 30000
#endif

/* Reads from the socket in one step, each at most IOTC_MQTT_BUFFER bytes
 * (EVT-3). */
#ifndef IOTC_RECV_PER_STEP
#define IOTC_RECV_PER_STEP 4
#endif

/* Plaintext waiting for the socket, as whole MQTT packets: the largest
 * packet the client can send, a publish with its topic and payload
 * included. A packet that doesn't fit fails, and is never cut. */
#ifndef IOTC_TX_QUEUE
#define IOTC_TX_QUEUE 2048
#endif

/* Each connecting state's time limit (CONN-4). */
#ifndef IOTC_RESOLVE_TIMEOUT_MS
#define IOTC_RESOLVE_TIMEOUT_MS 10000
#endif
#ifndef IOTC_TCP_TIMEOUT_MS
#define IOTC_TCP_TIMEOUT_MS 5000
#endif
#ifndef IOTC_TLS_TIMEOUT_MS
#define IOTC_TLS_TIMEOUT_MS 10000
#endif
#ifndef IOTC_CONNACK_TIMEOUT_MS
#define IOTC_CONNACK_TIMEOUT_MS 5000
#endif

/* What the application may publish when iotc_config_t's limit leaves it 0
 * (MQTT-12): so much a second, and so many seconds' worth saved. A device
 * that forwards for others needs limits of its own (forwarder-guide.md). */
#ifndef IOTC_LIMIT_MESSAGES_PER_S
#define IOTC_LIMIT_MESSAGES_PER_S 10
#endif
#ifndef IOTC_LIMIT_BYTES_PER_S
#define IOTC_LIMIT_BYTES_PER_S 32768
#endif
#ifndef IOTC_LIMIT_RESERVE_S
#define IOTC_LIMIT_RESERVE_S 60
#endif

/* Reconnect delays when iotc_config_t's backoff leaves them 0 (CONN-3). */
#ifndef IOTC_BACKOFF_BASE_MS
#define IOTC_BACKOFF_BASE_MS 1000
#endif
#ifndef IOTC_BACKOFF_MAX_MS
#define IOTC_BACKOFF_MAX_MS 60000
#endif

/* After a connection stayed up this long, the backoff starts again from
 * its base, when iotc_config_t's backoff leaves stable_ms 0 (CONN-3). */
#ifndef IOTC_BACKOFF_STABLE_MS
#define IOTC_BACKOFF_STABLE_MS 60000
#endif

/* The delay after a refusal that retrying won't fix, when iotc_config_t's
 * backoff leaves refused_ms 0 (CONN-9). */
#ifndef IOTC_REFUSED_DELAY_MS
#define IOTC_REFUSED_DELAY_MS 600000
#endif

/* The refused delay's largest limit, when iotc_config_t's backoff leaves
 * refused_max_ms 0 (CONN-10): 6 hours, or refused_ms if that is longer.
 * At most IOTC_REFUSED_CAP_MS, a day. */
#ifndef IOTC_REFUSED_MAX_MS
#define IOTC_REFUSED_MAX_MS 21600000
#endif

/* MQTT 3.1.1 only (R-17): a connection the server closes within
 * IOTC_EARLY_CLOSE_MS of CONNACK, IOTC_EARLY_CLOSES times in a row, counts
 * as refused, and the device waits the refused delay. 3.1.1 has no reason
 * code, so a clone that takes the session, or a server that closes the
 * connection for a policy breach, looks like a lost connection. 0 closes:
 * never. */
#ifndef IOTC_EARLY_CLOSE_MS
#define IOTC_EARLY_CLOSE_MS 10000
#endif
#ifndef IOTC_EARLY_CLOSES
#define IOTC_EARLY_CLOSES 3
#endif

/* The longest content type iotc_publish() takes (FWD-13); the forwarder
 * keeps this much of a received one. */
#ifndef IOTC_CONTENT_TYPE_MAX
#define IOTC_CONTENT_TYPE_MAX 64
#endif

/* How long iotc_disconnect() waits for DISCONNECT to go out (CONN-6). */
#ifndef IOTC_DISCONNECT_TIMEOUT_MS
#define IOTC_DISCONNECT_TIMEOUT_MS 1000
#endif

/* The longest Reason String kept from the server's DISCONNECT, for
 * IOTC_EV_DISCONNECTED (MQTT-1). A longer one is cut. */
#ifndef IOTC_REASON_STRING_MAX
#define IOTC_REASON_STRING_MAX 64
#endif

/* The longest topic name or filter, including the profile's limits (MQTT-10). */
#ifndef IOTC_TOPIC_MAX
#define IOTC_TOPIC_MAX 128
#endif

/* 1: MQTT 3.1.1 on coreMQTT 2.3.1; 0: MQTT 5 on coreMQTT 5.0.2, the default
 * (MQTT-1, MQTT-2). The build sets it (CMake's IOTC_MQTT_V311): everything
 * that includes iotc.h must agree. */
#ifndef IOTC_MQTT_V311
#define IOTC_MQTT_V311 0
#endif

/* The most detailed log level built in (LOG-3): -1 none, 0 errors, 1 warnings,
 * 2 info, 3 debug, as iotc_log_level_t. Events above it are left out of
 * the build. MEM-2 is measured with every event (decided by the owner on
 * 2026-12-08). */
#ifndef IOTC_LOG_LEVEL
#define IOTC_LOG_LEVEL 3
#endif

/* The identity (architecture, section 6). The IDevID's serialNumber, the
 * client ID by default (ID-10): a topic level, at most 64 characters
 * (api/schemas/common.schema.json). The CA certificates stored with the
 * IDevID that are sent with it (ID-6): labelled "<key>-ca", "<key>-ca-2"
 * and so on, as a factory leaves them. */
#ifndef IOTC_SERIAL_MAX
#define IOTC_SERIAL_MAX 64
#endif
#ifndef IOTC_ID_CA_MAX
#define IOTC_ID_CA_MAX 3
#endif

/* Mbed TLS's fixed pool, in bytes (MEM-3, R-15, R-18). On a Cortex-M4, in
 * QEMU (scripts/memory.sh firmware), the peak with the blocks' headers is
 * at most 33.1 KB: TLS 1.3, a server's certificates as large as AWS IoT
 * Core's, the device's own as large as its send buffer takes, two trust
 * anchors, and a full 16 KiB record arriving. With the tests' small
 * certificates it is 29.8 KB, and the same after 1,000 reconnects
 * (MEM-4). The reference firmware sets 36 KiB (firmware/CMakeLists.txt;
 * owner, 2026-12-15). On a 64-bit computer, whose pointers are twice the
 * size, the largest needs 39.0 KB (scripts/memory.sh), so the pool is
 * 44 KiB there (owner, 2026-12-24). A pool that is too small fails the
 * connection with IOTC_REASON_TLS_MEMORY; docs/memory.md, section 2.
 * PSA's buffer copies are off; with them on (TF-M), add two full records.
 * With IOTC_TLS_SMALL_RECORDS the receive buffer, and so the pool, is
 * 12 KiB smaller. */
#ifdef IOTC_TLS_SMALL_RECORDS
#define IOTC_TLS_RX_SAVED 12288
#else
#define IOTC_TLS_RX_SAVED 0
#endif
#ifndef IOTC_TLS_POOL
#define IOTC_TLS_POOL (UINTPTR_MAX > 0xFFFFFFFFU ? 45056 - IOTC_TLS_RX_SAVED : 38912 - IOTC_TLS_RX_SAVED)
#endif

/* The JSON writer's and reader's deepest nesting (api-design.md, section 6). */
#ifndef IOTC_JSON_DEPTH_MAX
#define IOTC_JSON_DEPTH_MAX 8
#endif

/* The registration module (api-design.md, section 5.3). The longest that your
 * sections can ever write must fit: a registration that doesn't is never
 * sent, and the device stays silent. */
#ifndef IOTC_REG_PAYLOAD_MAX
#define IOTC_REG_PAYLOAD_MAX 768
#endif
/* The health report's module (api-design.md, section 48): a report's bytes,
 * at most HLT-7's 1,200. Its own part and the work always fit in 900. */
#ifndef IOTC_HEALTH_PAYLOAD_MAX
#define IOTC_HEALTH_PAYLOAD_MAX 1200
#endif
/* The simple configuration model's are in iotc_cfg_simple.h, the
 * reconciled model's in recon/recon_config.h. */

#endif /* IOTC_CONFIG_H */
