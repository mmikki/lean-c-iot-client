/*
 * Spike: Mbed TLS's heap, counted (MEM-1, MEM-3). Mbed TLS takes its memory
 * through mbedtls_platform_set_calloc_free(); this counts what it holds, its
 * peak since start and since the last mark, and the number of allocations.
 * The client marks the start of each connection attempt.
 */
#ifndef SPIKE_HEAP_H
#define SPIKE_HEAP_H

#include <stddef.h>

typedef struct {
    size_t now;          /* bytes held */
    size_t peak;         /* since start */
    size_t peak_mark;    /* since the last heap_mark() */
    size_t allocs;
} heap_stats_t;

/* Before Mbed TLS's first allocation. Returns 0, or -1. */
int heap_install(void);

/* Start a new peak_mark from what is held now. */
void heap_mark(void);

heap_stats_t heap_stats(void);

#endif /* SPIKE_HEAP_H */
