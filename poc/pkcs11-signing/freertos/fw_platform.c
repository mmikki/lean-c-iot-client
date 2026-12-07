/*
 * PoC-1, part 3: what Mbed TLS 4, FreeRTOS-Plus-TCP and the shared client
 * need from the platform, on FreeRTOS in QEMU (mps2-an385).
 *
 * - Entropy. QEMU's board has no random number generator. The tests give a
 *   random seed in the configuration blob, and a PRNG stretches it.
 *   **TEST ONLY: this is not an entropy source.** A real board uses its
 *   TRNG here (requirements, SEC-2).
 * - Mbed TLS's mutexes (and in Mbed TLS 4 condition variables), on FreeRTOS
 *   semaphores, with a count of the live ones.
 * - Counting calloc/free for Mbed TLS, to measure its peak heap (MEM-1).
 * - newlib's malloc lock, so that Mbed TLS (newlib malloc) and FreeRTOS's
 *   heap_3 (also newlib malloc) can't corrupt each other's allocations.
 * - poc_now_us() from the tick count and SysTick.
 * - Exit through ARM semihosting, so QEMU exits with the firmware's code.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#include <mbedtls/build_info.h>
#include <mbedtls/platform.h>
#include <mbedtls/threading.h>
#if MBEDTLS_VERSION_MAJOR < 4
#include <mbedtls/entropy.h>
#endif

#include "fw.h"
#include "log.h"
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

static void prng_fill(uint8_t *out, size_t len)
{
    while (len > 0) {
        uint64_t v = splitmix64();
        size_t n = len < sizeof(v) ? len : sizeof(v);
        memcpy(out, &v, n);
        out += n;
        len -= n;
    }
}

#if MBEDTLS_VERSION_MAJOR >= 4
int mbedtls_platform_get_entropy(psa_driver_get_entropy_flags_t flags, size_t *estimate_bits,
                                 unsigned char *output, size_t output_size)
{
    (void) flags;
    if (!prng_seeded) {
        return PSA_ERROR_INSUFFICIENT_ENTROPY;
    }
    taskENTER_CRITICAL();
    prng_fill(output, output_size);
    taskEXIT_CRITICAL();
    *estimate_bits = 8 * output_size;   /* a lie, acceptable only in tests */
    return 0;
}
#else
/* MBEDTLS_ENTROPY_HARDWARE_ALT */
int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
    (void) data;
    if (!prng_seeded) {
        return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    }
    taskENTER_CRITICAL();
    prng_fill(output, len);
    taskEXIT_CRITICAL();
    *olen = len;
    return 0;
}
#endif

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

/* --- Mbed TLS threading ------------------------------------------------- */

static volatile int mutexes_live;

static SemaphoreHandle_t new_mutex(void)
{
    SemaphoreHandle_t m = xSemaphoreCreateMutex();
    if (m != NULL) {
        taskENTER_CRITICAL();
        mutexes_live++;
        taskEXIT_CRITICAL();
    }
    return m;
}

static void delete_mutex(SemaphoreHandle_t m)
{
    vSemaphoreDelete(m);
    taskENTER_CRITICAL();
    mutexes_live--;
    taskEXIT_CRITICAL();
}

#if MBEDTLS_VERSION_MAJOR >= 4
static int mutex_init(mbedtls_platform_mutex_t *m)
{
    *m = new_mutex();
    return *m != NULL ? 0 : MBEDTLS_ERR_THREADING_USAGE_ERROR;
}

static void mutex_destroy(mbedtls_platform_mutex_t *m)
{
    delete_mutex(*m);
}

static int mutex_lock(mbedtls_platform_mutex_t *m)
{
    return xSemaphoreTake(*m, portMAX_DELAY) == pdTRUE ? 0 : MBEDTLS_ERR_THREADING_USAGE_ERROR;
}

static int mutex_unlock(mbedtls_platform_mutex_t *m)
{
    return xSemaphoreGive(*m) == pdTRUE ? 0 : MBEDTLS_ERR_THREADING_USAGE_ERROR;
}

static int cond_init(mbedtls_platform_condition_variable_t *c)
{
    c->waiters = 0;
    c->sem = xSemaphoreCreateCounting(0x7fffffff, 0);
    return c->sem != NULL ? 0 : MBEDTLS_ERR_THREADING_USAGE_ERROR;
}

static void cond_destroy(mbedtls_platform_condition_variable_t *c)
{
    vSemaphoreDelete(c->sem);
}

static int cond_signal(mbedtls_platform_condition_variable_t *c)
{
    int wake = 0;
    taskENTER_CRITICAL();
    if (c->waiters > 0) {
        c->waiters--;
        wake = 1;
    }
    taskEXIT_CRITICAL();
    if (wake) {
        xSemaphoreGive(c->sem);
    }
    return 0;
}

static int cond_broadcast(mbedtls_platform_condition_variable_t *c)
{
    UBaseType_t n;
    taskENTER_CRITICAL();
    n = c->waiters;
    c->waiters = 0;
    taskEXIT_CRITICAL();
    while (n-- > 0) {
        xSemaphoreGive(c->sem);
    }
    return 0;
}

static int cond_wait(mbedtls_platform_condition_variable_t *c, mbedtls_platform_mutex_t *m)
{
    /* Counted as a waiter before the mutex is released, so a signal sent
     * in between is not lost: it leaves a count in the semaphore. */
    taskENTER_CRITICAL();
    c->waiters++;
    taskEXIT_CRITICAL();
    xSemaphoreGive(*m);
    xSemaphoreTake(c->sem, portMAX_DELAY);
    xSemaphoreTake(*m, portMAX_DELAY);
    return 0;
}
#else /* Mbed TLS 3.6: mutexes only */
static void mutex_init(mbedtls_threading_mutex_t *m)
{
    m->mutex = new_mutex();
    m->is_valid = m->mutex != NULL;
}

static void mutex_free(mbedtls_threading_mutex_t *m)
{
    if (m->is_valid) {
        delete_mutex(m->mutex);
        m->is_valid = 0;
    }
}

static int mutex_lock(mbedtls_threading_mutex_t *m)
{
    if (!m->is_valid) {
        return MBEDTLS_ERR_THREADING_BAD_INPUT_DATA;
    }
    return xSemaphoreTake(m->mutex, portMAX_DELAY) == pdTRUE ? 0 : MBEDTLS_ERR_THREADING_MUTEX_ERROR;
}

static int mutex_unlock(mbedtls_threading_mutex_t *m)
{
    if (!m->is_valid) {
        return MBEDTLS_ERR_THREADING_BAD_INPUT_DATA;
    }
    return xSemaphoreGive(m->mutex) == pdTRUE ? 0 : MBEDTLS_ERR_THREADING_MUTEX_ERROR;
}
#endif

/* --- Counting allocator for Mbed TLS ------------------------------------- */

static size_t mem_now, mem_peak, mem_allocs;

static void *counting_calloc(size_t n, size_t size)
{
    size_t bytes = n * size;
    uint8_t *p;

    if (size != 0 && bytes / size != n) {
        return NULL;
    }
    p = calloc(1, bytes + 8);
    if (p == NULL) {
        return NULL;
    }
    memcpy(p, &bytes, sizeof(bytes));
    taskENTER_CRITICAL();
    mem_now += bytes;
    mem_allocs++;
    if (mem_now > mem_peak) {
        mem_peak = mem_now;
    }
    taskEXIT_CRITICAL();
    return p + 8;
}

static void counting_free(void *ptr)
{
    size_t bytes;
    uint8_t *p = ptr;

    if (p == NULL) {
        return;
    }
    p -= 8;
    memcpy(&bytes, p, sizeof(bytes));
    taskENTER_CRITICAL();
    mem_now -= bytes;
    taskEXIT_CRITICAL();
    free(p);
}

void fw_mem_stats(size_t *now, size_t *peak, size_t *allocs)
{
    *now = mem_now;
    *peak = mem_peak;
    *allocs = mem_allocs;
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

/* --- Set-up, time and exit ----------------------------------------------- */

void fw_platform_init(void)
{
#if MBEDTLS_VERSION_MAJOR >= 4
    mbedtls_threading_set_alt(mutex_init, mutex_destroy, mutex_lock, mutex_unlock,
                              cond_init, cond_destroy, cond_signal, cond_broadcast, cond_wait);
#else
    mbedtls_threading_set_alt(mutex_init, mutex_free, mutex_lock, mutex_unlock);
#endif
    mbedtls_platform_set_calloc_free(counting_calloc, counting_free);
}

int fw_platform_finish(void)
{
    mbedtls_threading_free_alt();
    return mutexes_live;
}

#define SYST_RVR (*(volatile uint32_t *) 0xe000e014)
#define SYST_CVR (*(volatile uint32_t *) 0xe000e018)

uint64_t poc_now_us(void)
{
    TickType_t ticks;
    uint32_t load, val;

    taskENTER_CRITICAL();
    ticks = xTaskGetTickCount();
    load = SYST_RVR;
    val = SYST_CVR;
    taskEXIT_CRITICAL();
    return (uint64_t) ticks * 1000u + (uint64_t) (load - val) * 1000u / (load + 1u);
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
