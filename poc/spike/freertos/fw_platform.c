/*
 * Spike on FreeRTOS: what Mbed TLS and FreeRTOS-Plus-TCP need from the
 * platform, in QEMU's mps2-an385. From PoC-1's freertos/fw_platform.c,
 * without the threading: the spike's client runs in one task, so Mbed TLS
 * is built without MBEDTLS_THREADING_C. Mbed TLS's heap is counted by the
 * spike's own src/heap.c, as on Linux.
 *
 * - Entropy. QEMU's board has no random number generator. The tests give a
 *   random seed in the configuration blob, and a PRNG stretches it.
 *   **TEST ONLY: this is not an entropy source.** A real board uses its
 *   TRNG here (requirements, SEC-2).
 * - newlib's malloc lock: Mbed TLS (through src/heap.c) and FreeRTOS's
 *   heap_3 both use newlib's malloc, from different tasks.
 * - The clocks: poc_now_us() and mbedtls_ms_time(), from the tick count
 *   and SysTick.
 * - Exit through ARM semihosting, so QEMU exits with the firmware's code.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include <mbedtls/platform.h>
#include <mbedtls/platform_time.h>

#include "fw.h"
#include "platform.h"

/* --- Entropy: TEST ONLY ------------------------------------------------- */

static uint64_t prng_state;
static int prng_seeded;

void fw_seed_test_entropy(const uint8_t *seed, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        prng_state = (prng_state ^ seed[i]) * 0x100000001b3ull;   /* FNV-1a */
    }
    prng_seeded = len >= 32;
}

static uint64_t splitmix64(void)
{
    uint64_t z = (prng_state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

int mbedtls_platform_get_entropy(psa_driver_get_entropy_flags_t flags, size_t *estimate_bits,
                                 unsigned char *output, size_t output_size)
{
    (void) flags;
    if (!prng_seeded) {
        return PSA_ERROR_INSUFFICIENT_ENTROPY;
    }
    taskENTER_CRITICAL();
    for (size_t done = 0; done < output_size;) {
        uint64_t v = splitmix64();
        size_t n = output_size - done < sizeof(v) ? output_size - done : sizeof(v);
        memcpy(output + done, &v, n);
        done += n;
    }
    taskEXIT_CRITICAL();
    *estimate_bits = 8 * output_size;   /* a lie, acceptable only in tests */
    return 0;
}

/* FreeRTOS-Plus-TCP's random numbers, from the same test PRNG. */
BaseType_t xApplicationGetRandomNumber(uint32_t *number)
{
    taskENTER_CRITICAL();
    *number = (uint32_t) splitmix64();
    taskEXIT_CRITICAL();
    return pdTRUE;
}

uint32_t ulApplicationGetNextSequenceNumber(uint32_t a, uint16_t b, uint32_t c, uint16_t d)
{
    uint32_t n;
    (void) a; (void) b; (void) c; (void) d;
    xApplicationGetRandomNumber(&n);
    return n;
}

/* --- newlib's malloc lock ------------------------------------------------ */

struct _reent;

void __malloc_lock(struct _reent *r)
{
    (void) r;
    vTaskSuspendAll();
}

void __malloc_unlock(struct _reent *r)
{
    (void) r;
    (void) xTaskResumeAll();
}

/* --- Time and exit ------------------------------------------------------- */

#define SYST_RVR (*(volatile uint32_t *) 0xe000e014)
#define SYST_CVR (*(volatile uint32_t *) 0xe000e018)
#define SCB_ICSR (*(volatile uint32_t *) 0xe000ed04)
#define ICSR_PENDSTSET (1u << 26)

/* Monotonic. With interrupts masked, SysTick can wrap while its interrupt
 * waits, so the tick count is one behind the counter: PoC-1's version then
 * went back by up to a tick (a step measured as -1 ms). If the interrupt is
 * pending, the counter has wrapped: count the tick, and use a reading taken
 * after the check. */
uint64_t poc_now_us(void)
{
    TickType_t ticks;
    uint32_t load, val, again;
    bool pending;

    taskENTER_CRITICAL();
    ticks = xTaskGetTickCount();
    load = SYST_RVR;
    val = SYST_CVR;
    pending = (SCB_ICSR & ICSR_PENDSTSET) != 0u;
    again = SYST_CVR;
    taskEXIT_CRITICAL();
    if (pending) {
        ticks++;
        val = again;
    }
    return (uint64_t) ticks * 1000u + (uint64_t) (load - val) * 1000u / (load + 1u);
}

/* MBEDTLS_PLATFORM_MS_TIME_ALT (size/config). */
mbedtls_ms_time_t mbedtls_ms_time(void)
{
    return (mbedtls_ms_time_t) (poc_now_us() / 1000u);
}

void fw_exit(int code)
{
    /* SYS_EXIT_EXTENDED: QEMU exits with this code
     * (-semihosting-config enable=on,target=native). */
    uint32_t block[2] = { 0x20026u /* ADP_Stopped_ApplicationExit */, (uint32_t) code };
    register uint32_t r0 __asm__("r0") = 0x20u;
    register uint32_t *r1 __asm__("r1") = block;

    __asm__ volatile ("bkpt 0xab" : "+r" (r0) : "r" (r1) : "memory");
    for (;;) {
    }
}
