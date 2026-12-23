/*
 * 7a's firmware: FreeRTOS starts, a task writes the log contract's first
 * record on UART0 in the compact form (LOG-3), and the run ends with exit
 * code 0. tests/firmware/test_boot.py runs it in QEMU and decodes the
 * record as the device's log. Started by the boot loader (section 40), it
 * says which image it is too.
 */
#include <stdint.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "board.h"
#include "iotc_log_compact.h"
#include "iotc_log_ids.h"
#include "running.h"

static void boot_task(void *arg)
{
    const iotc_log_field_t f[1] = {
        { IOTC_KEY_VERSION, IOTC_FIELD_U32, { .u32 = IOTC_LOG_CONTRACT_VERSION } },
    };
    const iotc_log_event_t e = { IOTC_LOG_INFO, IOTC_LOG_CONTRACT, f, 1 };
    char line[64];
    char version[RUNNING_VERSION_MAX + 1U];
    const char place[2] = { running_place(), '\0' };
    size_t len = iotc_log_compact(line, sizeof(line) - 1U, &e);

    (void)arg;
    line[len++] = '\n';
    board_write(line, len);
    if (running_version(version)) {
        board_write("firmware: ", 10);
        board_write(place, 1);
        board_write(" ", 1);
        board_write(version, strlen(version));
        board_write("\n", 1);
    }
    vTaskDelay(pdMS_TO_TICKS(10));   /* the scheduler and its tick run */
    board_exit(0);
}

int main(void)
{
    if (xTaskCreate(boot_task, "boot", 512, NULL, tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
        return 1;
    }
    vTaskStartScheduler();
    return 2;   /* only if the scheduler couldn't start */
}
