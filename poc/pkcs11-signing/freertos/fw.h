/*
 * PoC-1, part 3: the firmware's own functions (fw_platform.c).
 */
#ifndef POC_FW_H
#define POC_FW_H

#include <stddef.h>
#include <stdint.h>

/* Register Mbed TLS's mutexes and the counting allocator. Call first. */
void fw_platform_init(void);

/* Free Mbed TLS's global mutexes. Returns the mutexes still alive: leaked,
 * since the client has freed everything else. */
int fw_platform_finish(void);

/* TEST ONLY: seed the PRNG that stands in for a TRNG. Needs >= 32 bytes. */
void fw_seed_test_entropy(const uint8_t *seed, size_t len);

/* Mbed TLS's heap: in use now, the peak, and the number of allocations. */
void fw_mem_stats(size_t *now, size_t *peak, size_t *allocs);

/* Stop QEMU with this exit code (semihosting). */
void fw_exit(int code) __attribute__((noreturn));

#endif /* POC_FW_H */
