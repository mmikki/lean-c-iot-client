#include "heap.h"

#include <stdlib.h>
#include <string.h>

#include <mbedtls/platform.h>

#define HEADER 16U   /* keeps the allocation aligned as malloc's */

static heap_stats_t stats;

static void *count_calloc(size_t n, size_t size)
{
    unsigned char *p;
    size_t bytes;

    if (size != 0U && n > ((size_t) -1 - HEADER) / size) {
        return NULL;
    }
    bytes = n * size;
    p = calloc(1, bytes + HEADER);
    if (p == NULL) {
        return NULL;
    }
    memcpy(p, &bytes, sizeof(bytes));
    stats.now += bytes;
    stats.allocs++;
    if (stats.now > stats.peak) {
        stats.peak = stats.now;
    }
    if (stats.now > stats.peak_mark) {
        stats.peak_mark = stats.now;
    }
    return p + HEADER;
}

static void count_free(void *ptr)
{
    size_t bytes;

    if (ptr == NULL) {
        return;
    }
    memcpy(&bytes, (unsigned char *) ptr - HEADER, sizeof(bytes));
    stats.now -= bytes;
    free((unsigned char *) ptr - HEADER);
}

int heap_install(void)
{
    return mbedtls_platform_set_calloc_free(count_calloc, count_free);
}

void heap_mark(void)
{
    stats.peak_mark = stats.now;
}

heap_stats_t heap_stats(void)
{
    return stats;
}
