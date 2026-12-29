/*
 * coreMQTT's calls where coreMQTT 5.0.2 (MQTT 5) and 2.3.1 (MQTT 3.1.1, the
 * IOTC_MQTT_V311 build, MQTT-2) differ: properties, and the server's
 * limits, which only MQTT 5 has. Everything else the core calls is the
 * same in both.
 */
#ifndef IOTC_MQTT_API_H
#define IOTC_MQTT_API_H

#include "iotc/iotc.h"

/* The largest packet the server takes, and how many QoS 1 publishes it
 * takes unacknowledged: MQTT 5's CONNACK says; MQTT 3.1.1 has no limit but
 * MQTT's own, the one coreMQTT 5.0.2 gives when CONNACK sets none. */
static inline uint32_t iotc_mqttv_server_max_packet(const MQTTContext_t *ctx)
{
#if IOTC_MQTT_V311
    (void)ctx;
    return 268435460U;   /* a remaining length of 268,435,455, and 5 bytes before it */
#else
    return ctx->connectionProperties.serverMaxPacketSize;
#endif
}

static inline uint16_t iotc_mqttv_server_receive_max(const MQTTContext_t *ctx)
{
#if IOTC_MQTT_V311
    (void)ctx;
    return UINT16_MAX;
#else
    return ctx->connectionProperties.serverReceiveMax;
#endif
}

/* Before a CONNACK is read: the server's limits back to MQTT's defaults,
 * which a property the CONNACK leaves out means (MQTT 5, 3.2.2.3).
 * coreMQTT 5.0.2 sets them once, in MQTT_Init(), and a CONNACK changes
 * only those it carries: a server's limit would outlive its connection
 * (docs/upstream-issues.md, UP-15). Not the client's own properties.
 * out and in: the QoS 1 records given MQTT_InitStatefulQoS(), each way. */
static inline void iotc_mqttv_server_defaults(MQTTContext_t *ctx, size_t out, size_t in)
{
#if IOTC_MQTT_V311
    (void)ctx, (void)out, (void)in;
#else
    MQTTConnectionProperties_t *p = &ctx->connectionProperties;

    /* CONNACK lowers coreMQTT's QoS 1 records to the server's Receive
     * Maximum, and nothing raises them again: back to the client's own. */
    ctx->outgoingPublishRecordMaxCount = out;
    ctx->incomingPublishRecordMaxCount = in;

    p->serverReceiveMax = UINT16_MAX;
    p->serverMaxQos = 2U;
    p->serverMaxPacketSize = 268435460U;   /* coreMQTT's MQTT_MAX_PACKET_SIZE, a private header's */
    p->isWildcardAvailable = 1U;
    p->isSubscriptionIdAvailable = 1U;
    p->isSharedAvailable = 1U;
    p->retainAvailable = 1U;
    p->serverTopicAliasMax = 0U;
#endif
}

/* What the server allows (MQTT 5, 3.2.2.3.4, .5 and .11): its Maximum QoS,
 * retained messages, and wildcard subscriptions. MQTT 3.1.1 says nothing:
 * all of them, as far as the client goes (QoS 1). */
static inline uint8_t iotc_mqttv_server_max_qos(const MQTTContext_t *ctx)
{
#if IOTC_MQTT_V311
    (void)ctx;
    return 1U;
#else
    return ctx->connectionProperties.serverMaxQos >= 1U ? 1U : 0U;
#endif
}

static inline bool iotc_mqttv_server_retain(const MQTTContext_t *ctx)
{
#if IOTC_MQTT_V311
    (void)ctx;
    return true;
#else
    return ctx->connectionProperties.retainAvailable != 0U;
#endif
}

static inline bool iotc_mqttv_server_wildcards(const MQTTContext_t *ctx)
{
#if IOTC_MQTT_V311
    (void)ctx;
    return true;
#else
    return ctx->connectionProperties.isWildcardAvailable != 0U;
#endif
}

#if IOTC_MQTT_V311
/* coreMQTT 2.3.1 knows no limit: apply it as 5.0.2 does. */
static inline MQTTStatus_t iotc_mqttv_within(MQTTStatus_t status, size_t total, uint32_t max, uint32_t *size)
{
    *size = total > UINT32_MAX ? UINT32_MAX : (uint32_t)total;
    return status == MQTTSuccess && total > max ? MQTTBadParameter : status;
}
#endif

/* A publish's properties (FWD-13): MQTT 5's, built for one PUBLISH; none
 * in MQTT 3.1.1, where iotc_publish() refuses them. */
typedef struct {
#if IOTC_MQTT_V311
    uint8_t none;
#else
    MQTTPropBuilder_t builder;
    uint8_t buf[IOTC_CONTENT_TYPE_MAX + 16U];   /* 2 + 5 + 3 + the content type */
    bool used;
#endif
} iotc_mqttv_props_t;

/* Build p's properties with this expiry, 0 for none. */
static inline MQTTStatus_t iotc_mqttv_props(iotc_mqttv_props_t *out, const iotc_props_t *p, uint32_t expiry_s)
{
#if IOTC_MQTT_V311
    (void)p;
    (void)expiry_s;
    out->none = 0;
    return MQTTSuccess;
#else
    MQTTStatus_t status = MQTTSuccess;

    out->used = false;
    if (p == NULL || (p->content_type == NULL && p->payload_format == 0U && expiry_s == 0U)) {
        return MQTTSuccess;
    }
    status = MQTTPropertyBuilder_Init(&out->builder, out->buf, sizeof(out->buf));
    if (status == MQTTSuccess && p->payload_format == 1U) {
        status = MQTTPropAdd_PayloadFormat(&out->builder, true, NULL);
    }
    if (status == MQTTSuccess && expiry_s != 0U) {
        status = MQTTPropAdd_MessageExpiry(&out->builder, expiry_s, NULL);
    }
    if (status == MQTTSuccess && p->content_type != NULL) {
        status = MQTTPropAdd_ContentType(&out->builder, p->content_type, p->content_type_len, NULL);
    }
    out->used = status == MQTTSuccess;
    return status;
#endif
}

/* A PUBLISH's whole size, with its properties; MQTTBadParameter if larger
 * than max. */
static inline MQTTStatus_t iotc_mqttv_publish_size(const MQTTPublishInfo_t *info, const iotc_mqttv_props_t *props,
                                                   uint32_t max, uint32_t *size)
{
#if IOTC_MQTT_V311
    size_t remaining = 0;
    size_t total = 0;
    MQTTStatus_t status = MQTT_GetPublishPacketSize(info, &remaining, &total);

    (void)props;
    return iotc_mqttv_within(status, total, max, size);
#else
    uint32_t remaining = 0;

    return MQTT_GetPublishPacketSize(info, props->used ? &props->builder : NULL, &remaining, size, max);
#endif
}

/* A subscription's retain options, which MQTT 3.1.1 hasn't (iotc_subscribe()
 * refuses them there). */
static inline void iotc_mqttv_sub_retain(MQTTSubscribeInfo_t *info, const iotc_sub_t *s)
{
#if IOTC_MQTT_V311
    (void)info;
    (void)s;
#else
    info->retainHandlingOption = (MQTTRetainHandling_t)s->retain_handling;
    info->retainAsPublishedOption = s->retain_as_published;
#endif
}

/* A SUBSCRIBE's or UNSUBSCRIBE's whole size, for one filter; as above. */
static inline MQTTStatus_t iotc_mqttv_sub_size(const MQTTSubscribeInfo_t *info, bool subscribe, uint32_t max,
                                               uint32_t *size)
{
#if IOTC_MQTT_V311
    size_t remaining = 0;
    size_t total = 0;
    MQTTStatus_t status = subscribe ? MQTT_GetSubscribePacketSize(info, 1, &remaining, &total)
                                    : MQTT_GetUnsubscribePacketSize(info, 1, &remaining, &total);

    return iotc_mqttv_within(status, total, max, size);
#else
    uint32_t remaining = 0;

    return subscribe ? MQTT_GetSubscribePacketSize(info, 1, NULL, &remaining, size, max)
                     : MQTT_GetUnsubscribePacketSize(info, 1, NULL, &remaining, size, max);
#endif
}

static inline MQTTStatus_t iotc_mqttv_publish(MQTTContext_t *ctx, const MQTTPublishInfo_t *info, uint16_t id,
                                              const iotc_mqttv_props_t *props)
{
#if IOTC_MQTT_V311
    (void)props;
    return MQTT_Publish(ctx, info, id);
#else
    return MQTT_Publish(ctx, info, id, props->used ? &props->builder : NULL);
#endif
}

static inline MQTTStatus_t iotc_mqttv_subscribe(MQTTContext_t *ctx, const MQTTSubscribeInfo_t *info,
                                                bool subscribe, uint16_t id)
{
#if IOTC_MQTT_V311
    return subscribe ? MQTT_Subscribe(ctx, info, 1, id) : MQTT_Unsubscribe(ctx, info, 1, id);
#else
    return subscribe ? MQTT_Subscribe(ctx, info, 1, id, NULL) : MQTT_Unsubscribe(ctx, info, 1, id, NULL);
#endif
}

/* DISCONNECT, "normal disconnection" in MQTT 5. */
static inline MQTTStatus_t iotc_mqttv_disconnect(MQTTContext_t *ctx)
{
#if IOTC_MQTT_V311
    return MQTT_Disconnect(ctx);
#else
    return MQTT_Disconnect(ctx, NULL, NULL);
#endif
}

#endif /* IOTC_MQTT_API_H */
