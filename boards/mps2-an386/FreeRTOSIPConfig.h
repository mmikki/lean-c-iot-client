/*
 * FreeRTOS-Plus-TCP for the firmware on QEMU's mps2-an386 (api-design.md,
 * section 17): one client with one TLS connection, IPv4, a static address
 * in QEMU's user network. From the spike's small configuration (MEM-6),
 * with what the FreeRTOS PAL (pal/freertos) needs:
 *
 * - select() and its signals: pal_wait() is FreeRTOS_select(), and
 *   pal_wake() is FreeRTOS_SignalSocket();
 * - the TCP callbacks: a connecting socket counts as writable before it is
 *   connected, so the PAL learns of the connection from its handler;
 * - DNS with callbacks, FreeRTOS_gethostbyname_a(), so a lookup never
 *   blocks the loop (EVT-5). No cache: Plus-TCP's cache refuses a name
 *   longer than its entries, and the client looks up once per connection.
 *
 * The rest is Plus-TCP's defaults (FreeRTOSIPConfigDefaults.h).
 */
#ifndef FREERTOS_IP_CONFIG_H
#define FREERTOS_IP_CONFIG_H

/* The UART carries the compact log only. */
#define ipconfigHAS_DEBUG_PRINTF                  0
#define ipconfigHAS_PRINTF                        0

#define ipconfigBYTE_ORDER                        pdFREERTOS_LITTLE_ENDIAN
#define ipconfigDRIVER_INCLUDED_RX_IP_CHECKSUM    1
#define ipconfigFILTER_OUT_NON_ETHERNET_II_FRAMES 1
#define ipconfigETHERNET_DRIVER_FILTERS_FRAME_TYPES 1
#define ipconfigPACKET_FILLER_SIZE                2U
#define ipconfigNETWORK_MTU                       1500U
#define ipconfigIS_VALID_PROG_ADDRESS(x)          ((x) != NULL)
#define portINLINE                                __inline

/* IPv4 only, as the client on this PAL; a static address. */
#define ipconfigUSE_IPv4                          1
#define ipconfigUSE_IPv6                          0
#define ipconfigUSE_DHCP                          0
#define ipconfigUSE_LLMNR                         0
#define ipconfigUSE_NBNS                          0
#define ipconfigUSE_NETWORK_EVENT_HOOK            1
#define ipconfigREPLY_TO_INCOMING_PINGS           1
#define ipconfigSUPPORT_OUTGOING_PINGS            0
#define ipconfigINCLUDE_FULL_INET_ADDR            1
#define ipconfigALLOW_SOCKET_SEND_WITHOUT_BIND    1

/* What the PAL uses. */
#define ipconfigSUPPORT_SELECT_FUNCTION           1
#define ipconfigSUPPORT_SIGNALS                   1
#define ipconfigUSE_CALLBACKS                     1
#define ipconfigUSE_DNS                           1
#define ipconfigDNS_USE_CALLBACKS                 1
#define ipconfigUSE_DNS_CACHE                     0
#define ipconfigDNS_REQUEST_ATTEMPTS              2

/* TCP. */
#define ipconfigUSE_TCP                           1
#define ipconfigUSE_TCP_WIN                       1
#define ipconfigTCP_HANG_PROTECTION               1
#define ipconfigTCP_HANG_PROTECTION_TIME          30
/* TCP's own keep-alive is off, Plus-TCP's default: MQTT's finds a dead
 * connection, at the time chosen for it, and TCP's would send a probe every
 * 20 s whatever that is (docs/health-report.md, section 7). A product that
 * sets MQTT's to 0 needs it on: nothing else finds a dead idle connection. */
#define ipconfigTCP_KEEP_ALIVE                    0

/* The tasks and the stack's memory: the spike's small configuration
 * (MEM-6), measured again in 7e. */
#define ipconfigIP_TASK_PRIORITY                  (configMAX_PRIORITIES - 2)
#define ipconfigIP_TASK_STACK_SIZE_WORDS          448   /* 1,792 B: 1,144 used in 7e (owner, 2026-12-09) */
#define nwRX_TASK_STACK_SIZE                      160   /* the MPS2 driver's receive task: 232 bytes */
#define ipconfigARP_CACHE_ENTRIES                 4
#define ipconfigMAX_ARP_RETRANSMISSIONS           5
#define ipconfigMAX_ARP_AGE                       150
#define ipconfigNUM_NETWORK_BUFFER_DESCRIPTORS    8     /* at most 2 were in use at once */
#define ipconfigEVENT_QUEUE_LENGTH                (ipconfigNUM_NETWORK_BUFFER_DESCRIPTORS + 5)
#define ipconfigTCP_WIN_SEG_COUNT                 16
/* Two full segments each way: a TLS record larger than the window takes
 * more round trips. */
#define ipconfigTCP_RX_BUFFER_LENGTH              (2 * 1460)
#define ipconfigTCP_TX_BUFFER_LENGTH              (2 * 1460)

/* Each packet that goes out: the PAL counts the client's TCP segments, and
 * those sent again, for the health report (pal/freertos/segments.h). */
#include <stddef.h>
#include <stdint.h>
void iotc_pal_freertos_sent(const uint8_t *frame, size_t len);
#define iptraceNETWORK_INTERFACE_OUTPUT(len, frame) iotc_pal_freertos_sent((frame), (len))

#endif /* FREERTOS_IP_CONFIG_H */
