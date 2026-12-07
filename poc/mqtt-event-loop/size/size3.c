/* PoC-2, question 5: the same use of coreMQTT 2.3.1 as the client's, linked
 * with unused code removed (scripts/size.sh). */
#include "core_mqtt.h"
#include "core_mqtt_state.h"
#include "common.h"
static void cb(MQTTContext_t *c, MQTTPacketInfo_t *p, MQTTDeserializedInfo_t *d)
{ uint8_t *codes; size_t n; (void) c; (void) d; MQTT_GetSubAckStatusCodes(p, &codes, &n); }
int main(void)
{
    TransportInterface_t t = { .recv = t_recv, .send = t_send };
    MQTTFixedBuffer_t fb = { buffer, sizeof buffer }, ob = { out, sizeof out };
    MQTTConnectInfo_t ci = { .pClientIdentifier = "x", .clientIdentifierLength = 1 };
    MQTTPublishInfo_t pi = { .qos = MQTTQoS1, .pTopicName = "t", .topicNameLength = 1 };
    MQTTSubscribeInfo_t si = { .qos = MQTTQoS1, .pTopicFilter = "t", .topicFilterLength = 1 };
    MQTTStateCursor_t cur = MQTT_STATE_CURSOR_INITIALIZER;
    size_t r, s; bool sp;
    MQTT_Init(&ctx, &t, now, cb, &fb);
    MQTT_InitStatefulQoS(&ctx, o, 2, i, 4);
    MQTT_GetConnectPacketSize(&ci, NULL, &r, &s);
    MQTT_SerializeConnect(&ci, NULL, r, &ob);
    MQTT_Connect(&ctx, &ci, NULL, 0, &sp);
    MQTT_GetPublishPacketSize(&pi, &r, &s);
    MQTT_Publish(&ctx, &pi, MQTT_GetPacketId(&ctx));
    MQTT_Subscribe(&ctx, &si, 1, MQTT_GetPacketId(&ctx));
    MQTT_PublishToResend(&ctx, &cur);
    MQTT_ProcessLoop(&ctx);
    MQTT_Disconnect(&ctx);
    return 0;
}
