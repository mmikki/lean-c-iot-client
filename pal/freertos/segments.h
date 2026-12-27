/*
 * The client's TCP segments (HLT-6), counted from the packets that go out:
 * within the FreeRTOS PAL, as FreeRTOS-Plus-TCP counts none itself. Its
 * trace macro sees each one, and the board's FreeRTOSIPConfig.h sends it
 * here:
 *
 *     #include <stddef.h>
 *     #include <stdint.h>
 *     void iotc_pal_freertos_sent(const uint8_t *frame, size_t len);
 *     #define iptraceNETWORK_INTERFACE_OUTPUT(len, frame) iotc_pal_freertos_sent((frame), (len))
 *
 * Without that nothing is known, and the report leaves the numbers out.
 * No FreeRTOS in here, so that the unit tests can give it packets.
 */
#ifndef IOTC_PAL_FREERTOS_SEGMENTS_H
#define IOTC_PAL_FREERTOS_SEGMENTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The IP task: an Ethernet frame that goes out. */
void iotc_pal_freertos_sent(const uint8_t *frame, size_t len);

/* The client's task, before it connects: count what goes to this address
 * and port, both in network order. */
void iotc_pal_freertos_segments_to(const uint8_t ip[4], uint16_t port);

/* Since the start. false: no packet was ever seen. */
bool iotc_pal_freertos_segments(uint32_t *sent, uint32_t *resent);

#endif /* IOTC_PAL_FREERTOS_SEGMENTS_H */
