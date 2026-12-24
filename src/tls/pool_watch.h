/*
 * Whether Mbed TLS's pool ran out (pool_watch.c). Without Mbed TLS's
 * headers, which not every library that needs this has.
 */
#ifndef IOTC_POOL_WATCH_H
#define IOTC_POOL_WATCH_H

#include <stdbool.h>
#include <stddef.h>

/* Whether an allocation has failed since iotc_tls_pool_watch(). Mbed TLS
 * doesn't always say so: while it verifies a certificate, a failed
 * allocation only makes the certificate untrusted. */
void iotc_tls_pool_watch(void);
bool iotc_tls_pool_ran_out(void);
/* The pool's memory_buffer_alloc.c calls this in place of
 * mbedtls_platform_set_calloc_free() (CMakeLists.txt). In a build where it
 * doesn't, iotc_tls_pool_ran_out() is always false. */
int iotc_tls_set_calloc_free(void *(*calloc_func)(size_t, size_t), void (*free_func)(void *));

#endif /* IOTC_POOL_WATCH_H */
