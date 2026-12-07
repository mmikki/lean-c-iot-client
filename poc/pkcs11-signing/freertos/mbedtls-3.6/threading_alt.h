/*
 * PoC-1, part 3: Mbed TLS 3.6's mutex type on FreeRTOS
 * (MBEDTLS_THREADING_ALT). The functions are in fw_platform.c.
 */
#ifndef POC_THREADING_ALT_H
#define POC_THREADING_ALT_H

#include "FreeRTOS.h"
#include "semphr.h"

typedef struct {
    SemaphoreHandle_t mutex;
    char is_valid;
} mbedtls_threading_mutex_t;

#endif /* POC_THREADING_ALT_H */
