/*
 * Notices when Mbed TLS's pool runs out (IOTC_REASON_TLS_MEMORY). Apart from
 * pool.c, in the library that is linked wherever TF-PSA-Crypto is: its
 * memory_buffer_alloc.c calls iotc_tls_set_calloc_free() in any program that
 * uses the allocator, the client in it or not.
 */
#include <mbedtls/platform.h>

#include "pool_watch.h"

static void *(*pool_calloc)(size_t n, size_t size);
static bool ran_out;

static void *watched_calloc(size_t n, size_t size)
{
    void *p = pool_calloc(n, size);

    if (p == NULL && n != 0U && size != 0U) {
        ran_out = true;
    }
    return p;
}

int iotc_tls_set_calloc_free(void *(*calloc_func)(size_t, size_t), void (*free_func)(void *))
{
    pool_calloc = calloc_func;
    return mbedtls_platform_set_calloc_free(watched_calloc, free_func);
}

void iotc_tls_pool_watch(void)
{
    ran_out = false;
}

bool iotc_tls_pool_ran_out(void)
{
    return ran_out;
}
