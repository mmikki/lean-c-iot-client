/*
 * Spike on FreeRTOS: FreeRTOS's heap (pvPortMalloc), as heap_3 does it on
 * newlib's malloc, but counted, to measure the network stack (MEM-6).
 *
 * Only FreeRTOS-Plus-TCP allocates here: the client task and the idle task
 * have static stacks (fw_main.c), the kernel's timers are off, and Mbed TLS
 * and the client use the C library's calloc directly (src/heap.c). So what
 * this counts is the network stack's dynamic RAM: the IP task's stack and
 * TCB, its event queue, the network buffers (BufferAllocation_2), the
 * sockets, their TCP windows and stream buffers, and the socket set.
 */
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "fw.h"

#define HEADER 8U

static size_t now, peak, allocs;

void *pvPortMalloc(size_t size)
{
    unsigned char *p;

    vTaskSuspendAll();
    p = malloc(size + HEADER);
    if (p != NULL) {
        memcpy(p, &size, sizeof(size));
        now += size;
        allocs++;
        if (now > peak) {
            peak = now;
        }
    }
    (void) xTaskResumeAll();
    if (p == NULL) {
        vApplicationMallocFailedHook();
        return NULL;
    }
    return p + HEADER;
}

void vPortFree(void *pv)
{
    size_t size;

    if (pv == NULL) {
        return;
    }
    vTaskSuspendAll();
    memcpy(&size, (unsigned char *) pv - HEADER, sizeof(size));
    now -= size;
    free((unsigned char *) pv - HEADER);
    (void) xTaskResumeAll();
}

void vPortHeapResetState(void)
{
}

void rtos_heap_stats(size_t *now_out, size_t *peak_out, size_t *allocs_out)
{
    *now_out = now;
    *peak_out = peak;
    *allocs_out = allocs;
}
