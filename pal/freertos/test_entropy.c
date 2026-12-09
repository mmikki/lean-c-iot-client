/*
 * TEST ONLY: iotc_pal_freertos_entropy() for QEMU, whose boards have no
 * random number generator. **This is not an entropy source.** A PRNG
 * (SplitMix64) stretches a seed that the test gives the firmware. A
 * product's firmware reads its TRNG instead (requirements, SEC-2), and
 * doesn't link this file.
 */
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "iotc_pal_freertos.h"
#include "test_entropy.h"

static uint64_t state;
static bool seeded;

void iotc_test_entropy_seed(const uint8_t *seed, size_t len)
{
    taskENTER_CRITICAL();
    for (size_t i = 0; i < len; i++) {
        state = (state ^ seed[i]) * 0x100000001b3ULL;   /* FNV-1a */
    }
    seeded = len >= 32U;
    taskEXIT_CRITICAL();
}

static uint64_t splitmix64(void)
{
    uint64_t z = (state += 0x9e3779b97f4a7c15ULL);

    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

bool iotc_pal_freertos_entropy(uint8_t *buf, size_t len)
{
    bool ok;

    taskENTER_CRITICAL();
    ok = seeded;
    for (size_t done = 0; ok && done < len;) {
        uint64_t v = splitmix64();
        size_t n = len - done < sizeof(v) ? len - done : sizeof(v);

        memcpy(buf + done, &v, n);
        done += n;
    }
    taskEXIT_CRITICAL();
    return ok;
}
