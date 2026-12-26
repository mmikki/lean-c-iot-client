/*
 * FreeRTOS's configuration for the firmware on the mps2-an386 (Cortex-M4,
 * the ARM_CM4F port). From the spike's (poc/spike/freertos), with heap_4 in
 * place of newlib's malloc, whose low-water mark the figures report (MEM-6).
 */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

void vAssertCalled(const char *file, int line);
#define configASSERT(x) \
    if ((x) == 0) vAssertCalled(__FILE__, __LINE__)

#define configUSE_PREEMPTION 1
#define configUSE_TIME_SLICING 1
#define configUSE_IDLE_HOOK 0
#define configUSE_TICK_HOOK 0
/* The idle task sleeps until a task or an interrupt has work, so an idle
 * board takes a few percent of one of the computer's cores in QEMU, not all of it. */
#define configUSE_TICKLESS_IDLE 1
#define configCPU_CLOCK_HZ ((unsigned long)25000000)   /* the board's 25 MHz */
#define configTICK_RATE_HZ ((TickType_t)1000)
#define configMINIMAL_STACK_SIZE ((unsigned short)256)
#define configTOTAL_HEAP_SIZE ((size_t)(64 * 1024))
#define configMAX_TASK_NAME_LEN 10
#define configUSE_TRACE_FACILITY 0
#define configTICK_TYPE_WIDTH_IN_BITS TICK_TYPE_WIDTH_32_BITS
#define configIDLE_SHOULD_YIELD 0
#define configMAX_PRIORITIES 8
#define configUSE_MUTEXES 1
#define configUSE_RECURSIVE_MUTEXES 1
#define configUSE_COUNTING_SEMAPHORES 1
#define configUSE_TASK_NOTIFICATIONS 1
#define configSUPPORT_DYNAMIC_ALLOCATION 1
#define configSUPPORT_STATIC_ALLOCATION 1     /* the client task's stack, outside the heap */
#define configKERNEL_PROVIDED_STATIC_MEMORY 1
#define configUSE_MALLOC_FAILED_HOOK 1
#define configCHECK_FOR_STACK_OVERFLOW 2
#define configUSE_TIMERS 1
#define configTIMER_TASK_PRIORITY (configMAX_PRIORITIES - 1)
#define configTIMER_QUEUE_LENGTH 8
#define configTIMER_TASK_STACK_DEPTH configMINIMAL_STACK_SIZE

#define INCLUDE_uxTaskGetStackHighWaterMark 1
#define INCLUDE_xTaskGetCurrentTaskHandle 1
#define INCLUDE_xTaskGetHandle 1
#define INCLUDE_vTaskDelay 1
#define INCLUDE_vTaskDelete 1
#define INCLUDE_vTaskSuspend 1
#define INCLUDE_xTaskGetSchedulerState 1

/* Interrupt priorities: the top 3 bits count, as on most Cortex-M4s. */
#define configPRIO_BITS 3
#define configKERNEL_INTERRUPT_PRIORITY (7 << (8 - configPRIO_BITS))
#define configMAX_SYSCALL_INTERRUPT_PRIORITY (5 << (8 - configPRIO_BITS))
#define configMAC_INTERRUPT_PRIORITY 6   /* the Ethernet controller's, below the line above */

#endif /* FREERTOS_CONFIG_H */
