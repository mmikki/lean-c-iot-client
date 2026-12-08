/*
 * Mbed TLS's memory: a fixed pool set at build time (MEM-3, R-15), not the
 * C library's heap.
 */
#include <stdbool.h>

#include <mbedtls/memory_buffer_alloc.h>

#include "iotc/iotc_config.h"
#include "tls.h"

static unsigned char pool[IOTC_TLS_POOL];
static bool ready;

void iotc_tls_pool_init(void)
{
    if (!ready) {
        mbedtls_memory_buffer_alloc_init(pool, sizeof(pool));
        ready = true;
    }
}

void (*iotc_tls_release)(void);
