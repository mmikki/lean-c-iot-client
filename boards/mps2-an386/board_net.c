/*
 * The mps2-an386's network (board_net.h): Plus-TCP's MPS2_AN385 driver for
 * the LAN9118, which QEMU gives the AN386 as it does the AN385.
 */
#include "board_net.h"

#include "FreeRTOS.h"
#include "semphr.h"
#include "FreeRTOS_IP.h"

/* QEMU's default MAC address: one board in each user network. */
static const uint8_t mac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };

#define ETHERNET_IRQ 13U
#define NVIC_IPR ((volatile uint8_t *)0xE000E400UL)

static SemaphoreHandle_t up;
static NetworkInterface_t interface;

NetworkInterface_t *pxMPS2_FillInterfaceDescriptor(BaseType_t xEMACIndex, NetworkInterface_t *pxInterface);

bool board_net_start(const board_net_t *net)
{
    static NetworkEndPoint_t endpoint;

    up = xSemaphoreCreateBinary();
    if (up == NULL) {
        return false;
    }
    /* The driver's interrupt calls FreeRTOS's FromISR functions: its
     * priority is below configMAX_SYSCALL_INTERRUPT_PRIORITY's. */
    NVIC_IPR[ETHERNET_IRQ] = (uint8_t)(configMAC_INTERRUPT_PRIORITY << (8 - configPRIO_BITS));
    (void)pxMPS2_FillInterfaceDescriptor(0, &interface);
    FreeRTOS_FillEndPoint(&interface, &endpoint, net->ip, net->mask, net->gateway, net->dns, mac);
    return FreeRTOS_IPInit_Multi() == pdPASS;
}

bool board_net_wait_up(uint32_t timeout_ms)
{
    if (xSemaphoreTake(up, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        return false;
    }
    (void)xSemaphoreGive(up);   /* up stays up: the next caller sees it too */
    return true;
}

bool board_net_up(void)
{
    return interface.pfGetPhyLinkStatus(&interface) != pdFALSE;
}

/* Plus-TCP's hook, from the IP task. */
void vApplicationIPNetworkEventHook_Multi(eIPCallbackEvent_t eNetworkEvent, struct xNetworkEndPoint *pxEndPoint)
{
    (void)pxEndPoint;
    if (eNetworkEvent == eNetworkUp) {
        (void)xSemaphoreGive(up);
    }
}
