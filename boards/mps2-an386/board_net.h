/*
 * The mps2-an386's network: its LAN9118 Ethernet controller, which QEMU
 * models, under FreeRTOS-Plus-TCP's MPS2_AN385 driver, with a static IPv4
 * address (FreeRTOSIPConfig.h). In QEMU's user network the host is
 * 10.0.2.2:
 *
 *     static const board_net_t net = {
 *         { 10, 0, 2, 15 }, { 255, 255, 255, 0 }, { 10, 0, 2, 2 }, { 10, 0, 2, 2 } };
 *     board_net_start(&net);        // before vTaskStartScheduler()
 *     ...
 *     board_net_wait_up(5000);      // in a task
 *
 * A firmware that links the network links the board_net library.
 */
#ifndef BOARD_NET_H
#define BOARD_NET_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t ip[4];
    uint8_t mask[4];
    uint8_t gateway[4];
    uint8_t dns[4];         /* the DNS server Plus-TCP asks */
} board_net_t;

/* Start Plus-TCP's IP task and the driver. true on success. */
bool board_net_start(const board_net_t *net);

/* From a task, once the scheduler runs: wait until the network is up.
 * true if it is. */
bool board_net_wait_up(uint32_t timeout_ms);

#endif /* BOARD_NET_H */
