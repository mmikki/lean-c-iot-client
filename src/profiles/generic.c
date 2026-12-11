/* Any MQTT server: MQTT's own limits only (CLOUD-1). The topic length is
 * the build's (IOTC_TOPIC_MAX), the payload the packet's. */
#include "core.h"

static const iotc_profile_t generic = {
    .topic_max = UINT16_MAX,
    .slashes_max = UINT8_MAX,
    .client_id_max = UINT16_MAX,
    .keep_alive_min = 0,
    .keep_alive_max = UINT16_MAX,
    .payload_max = UINT32_MAX,
    .alpn = NULL,
    .publish_per_s = 0,
};

const iotc_profile_t *iotc_profile_generic(void)
{
    return &generic;
}
