/*
 * AWS IoT Core (CLOUD-2), from its quotas: "AWS IoT Core endpoints and
 * quotas", message broker and protocol limits, and "Designing MQTT Topics
 * for AWS IoT Core" (read 2026-12-08):
 * - a topic of at most 256 bytes and 7 forward slashes, in a publish or a
 *   subscription. Basic Ingest's $aws/rules/<rule>/ prefix, which AWS leaves
 *   out of both counts, is counted here: stricter, never wrong;
 * - a client ID of at most 128 bytes;
 * - a keep-alive from 30 to 1200 s: AWS treats a shorter one as 30 s, and 0
 *   or a longer one as 1200 s, so the client does too, and pings to match;
 * - a payload of at most 128 KB, read as 128,000 bytes: AWS doesn't say
 *   which kilobyte, and the smaller is never wrong;
 * - ALPN x-amzn-mqtt-ca on port 443 (CONN-7);
 * - 100 publish requests a second per connection, inbound and outbound
 *   together, not adjustable; more are discarded (read 2026-12-11). The
 *   client doesn't enforce it: modules such as the forwarder read it
 *   (FWD-18).
 * Not checked: 50 subscriptions per connection, adjustable per account.
 */
#include "core.h"

static const iotc_profile_t aws_iot = {
    .topic_max = 256,
    .slashes_max = 7,
    .client_id_max = 128,
    .keep_alive_min = 30,
    .keep_alive_max = 1200,
    .payload_max = 128000U,
    .alpn = "x-amzn-mqtt-ca",
    .publish_per_s = 100,
};

const iotc_profile_t *iotc_profile_aws_iot(void)
{
    return &aws_iot;
}
