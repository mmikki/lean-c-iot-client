/* PoC-2, question 5: the same use of coreMQTT 5.0.2 as the client's, without
 * MQTT 5 features, linked with unused code removed (scripts/size.sh). */
#include "core_mqtt.h"
#include "core_mqtt_state.h"
#include "common.h"
static bool cb(MQTTContext_t *c, MQTTPacketInfo_t *p, MQTTDeserializedInfo_t *d,
               MQTTSuccessFailReasonCode_t *rc, MQTTPropBuilder_t *sp, MQTTPropBuilder_t *gp)
{ uint8_t *codes; size_t n; (void) c; (void) d; (void) rc; (void) sp; (void) gp;
  MQTT_GetSubAckStatusCodes(p, &codes, &n); return true; }
static uint8_t props[16];
int main(void)
{
    TransportInterface_t t = { .recv = t_recv, .send = t_send };
    MQTTFixedBuffer_t fb = { buffer, sizeof buffer }, ob = { out, sizeof out };
    MQTTConnectInfo_t ci = { .pClientIdentifier = "x", .clientIdentifierLength = 1 };
    MQTTPublishInfo_t pi = { .qos = MQTTQoS1, .pTopicName = "t", .topicNameLength = 1 };
    MQTTSubscribeInfo_t si = { .qos = MQTTQoS1, .pTopicFilter = "t", .topicFilterLength = 1 };
    MQTTStateCursor_t cur = MQTT_STATE_CURSOR_INITIALIZER;
    uint32_t r, s; size_t pr, ps; bool sp;
    MQTT_Init(&ctx, &t, now, cb, &fb);
    MQTT_InitStatefulQoS(&ctx, o, 2, i, 4, props, sizeof props);
    MQTT_GetConnectPacketSize(&ci, NULL, NULL, NULL, &r, &s);
    MQTT_SerializeConnect(&ci, NULL, NULL, NULL, r, &ob);
    MQTT_Connect(&ctx, &ci, NULL, 0, &sp, NULL, NULL);
    (void) pr; (void) ps;
    MQTT_Publish(&ctx, &pi, MQTT_GetPacketId(&ctx), NULL);
    MQTT_Subscribe(&ctx, &si, 1, MQTT_GetPacketId(&ctx), NULL);
    MQTT_PublishToResend(&ctx, &cur);
    MQTT_ProcessLoop(&ctx);
    MQTT_Disconnect(&ctx, NULL, NULL);
    return (int) sizeof(MQTTContext_t);
}
