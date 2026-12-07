/*
 * PoC-1: Mbed TLS 4's threading types on FreeRTOS (MBEDTLS_THREADING_ALT).
 * The functions are in fw_platform.c.
 *
 * The mutex is a plain FreeRTOS mutex: not recursive, so a task that takes
 * it twice waits forever, as with pthreads. That keeps R-9's rule the same
 * on both platforms.
 */
#ifndef POC_THREADING_ALT_H
#define POC_THREADING_ALT_H

#include "FreeRTOS.h"
#include "semphr.h"

typedef SemaphoreHandle_t mbedtls_platform_mutex_t;

typedef struct {
    SemaphoreHandle_t sem;          /* counting: one give per waiter woken */
    volatile UBaseType_t waiters;
} mbedtls_platform_condition_variable_t;

#endif /* POC_THREADING_ALT_H */
