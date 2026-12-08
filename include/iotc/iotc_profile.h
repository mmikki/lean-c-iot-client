/*
 * lean-c-iot-client: cloud profiles (CLOUD-1 to CLOUD-3). A profile holds a
 * cloud service's rules and limits: ALPN, client ID rules, topic length and
 * levels, keep-alive and message size. The client checks topics against it
 * before sending (MQTT-10).
 */
#ifndef IOTC_PROFILE_H
#define IOTC_PROFILE_H

#include "iotc_types.h"

typedef struct iotc_profile iotc_profile_t;

/* Any MQTT server: MQTT's own limits only (CLOUD-1). */
const iotc_profile_t *iotc_profile_generic(void);
/* AWS IoT Core (CLOUD-2). */
const iotc_profile_t *iotc_profile_aws_iot(void);

#endif /* IOTC_PROFILE_H */
