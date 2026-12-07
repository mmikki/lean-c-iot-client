/* Upstream issue UP-3 (docs/upstream-issues.md): read the Reason String of
 * a PUBACK, SUBACK and DISCONNECT through coreMQTT's public API, as an
 * application would. Build and run it in the container, against a coreMQTT
 * source tree S:
 *
 *   scripts/podman.sh sh -c 'S=third_party/coremqtt-5/source; \
 *       gcc -I$S/include -I$S/interface -Isrc -DPOC_MQTT5=1 probes/reason_strings.c \
 *           src/log.c $S/core_mqtt*.c -o build/reason_strings && build/reason_strings 2>/dev/null'
 *
 * coreMQTT 5.0.2 fails all three; main at 1d2a3ea fails PUBACK and
 * DISCONNECT. */
#include <stdio.h>
#include <string.h>
#include "core_mqtt.h"
#include "core_mqtt_serializer.h"

static void reason(const char *what, MQTTStatus_t s, MQTTPropBuilder_t *b)
{
    size_t i = 0; const char *t = NULL; size_t n = 0;
    printf("%-10s deserialize=%s currentIndex=%zu bufferLength=%zu: ", what, MQTT_Status_strerror(s),
           b->currentIndex, b->bufferLength);
    s = MQTTPropGet_ReasonString(b, &i, &t, &n);
    if (s == MQTTSuccess) {
        printf("reason string '%.*s'\n", (int) n, t);
    } else {
        printf("no reason string: %s\n", MQTT_Status_strerror(s));
    }
}

int main(void)
{
    MQTTConnectionProperties_t cp; memset(&cp, 0, sizeof cp);
    cp.requestProblemInfo = true; cp.maxPacketSize = 1024;
    /* PUBACK id 1, reason 0x87, properties: Reason String "no". */
    uint8_t puback[] = { 0x00, 0x01, 0x87, 0x05, 0x1F, 0x00, 0x02, 'n', 'o' };
    /* SUBACK id 2, properties: Reason String "no", then reason code 0x87. */
    uint8_t suback[] = { 0x00, 0x02, 0x05, 0x1F, 0x00, 0x02, 'n', 'o', 0x87 };
    /* DISCONNECT 0x8E, properties: Reason String "no". */
    uint8_t disc[] = { 0x8E, 0x05, 0x1F, 0x00, 0x02, 'n', 'o' };
    MQTTPacketInfo_t p; MQTTReasonCodeInfo_t rc; MQTTPropBuilder_t b; uint16_t id;

    memset(&p, 0, sizeof p); memset(&rc, 0, sizeof rc); memset(&b, 0, sizeof b);
    p.type = MQTT_PACKET_TYPE_PUBACK; p.pRemainingData = puback; p.remainingLength = sizeof puback;
    reason("PUBACK", MQTT_DeserializeAck(&p, &id, &rc, &b, &cp), &b);

    memset(&p, 0, sizeof p); memset(&rc, 0, sizeof rc); memset(&b, 0, sizeof b);
    p.type = MQTT_PACKET_TYPE_SUBACK; p.pRemainingData = suback; p.remainingLength = sizeof suback;
    reason("SUBACK", MQTT_DeserializeAck(&p, &id, &rc, &b, &cp), &b);

    memset(&p, 0, sizeof p); memset(&rc, 0, sizeof rc); memset(&b, 0, sizeof b);
    p.type = MQTT_PACKET_TYPE_DISCONNECT; p.pRemainingData = disc; p.remainingLength = sizeof disc;
    reason("DISCONNECT", MQTT_DeserializeDisconnect(&p, 1024, &rc, &b), &b);
    return 0;
}
