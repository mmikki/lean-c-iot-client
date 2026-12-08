/*
 * lean-c-iot-client: build-time settings (MEM-3). Every buffer, queue and
 * table has a fixed size, set here. A product overrides them in its own
 * file, named by IOTC_CONFIG_FILE, or with -D on the command line.
 */
#ifndef IOTC_CONFIG_H
#define IOTC_CONFIG_H

#ifdef IOTC_CONFIG_FILE
#include IOTC_CONFIG_FILE
#endif

/* Commands from other tasks waiting for the loop (API-2). */
#ifndef IOTC_COMMAND_QUEUE_LEN
#define IOTC_COMMAND_QUEUE_LEN 8
#endif

/* Unacknowledged QoS 1 publishes (MQTT-5). */
#ifndef IOTC_QOS1_SLOTS
#define IOTC_QOS1_SLOTS 4
#endif

/* coreMQTT's buffer: the largest packet the client can receive (MQTT-8).
 * Reported to the cloud as client.max_packet (REG-10). */
#ifndef IOTC_MQTT_BUFFER
#define IOTC_MQTT_BUFFER 1024
#endif

/* The longest topic name or filter, including the profile's limits (MQTT-10). */
#ifndef IOTC_TOPIC_MAX
#define IOTC_TOPIC_MAX 128
#endif

/* The JSON writer's and reader's deepest nesting (api-design.md, section 6). */
#ifndef IOTC_JSON_DEPTH_MAX
#define IOTC_JSON_DEPTH_MAX 8
#endif

/* The registration module (api-design.md, section 5.3). */
#ifndef IOTC_REG_PAYLOAD_MAX
#define IOTC_REG_PAYLOAD_MAX 512
#endif
#ifndef IOTC_REG_ACK_MAX
#define IOTC_REG_ACK_MAX 128
#endif
#ifndef IOTC_REG_DOMAINS_MAX
#define IOTC_REG_DOMAINS_MAX 4      /* the application's, beside debug and mqtt */
#endif
#ifndef IOTC_REG_VERSION_MAX
#define IOTC_REG_VERSION_MAX 64     /* api/schemas/common.schema.json, domainVersion */
#endif

#endif /* IOTC_CONFIG_H */
