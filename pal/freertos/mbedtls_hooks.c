/*
 * What Mbed TLS asks of the platform, without a PAL to call it with:
 * entropy and a millisecond clock, from the FreeRTOS PAL
 * (iotc_pal_freertos.h), and a gmtime_r() that needs no C heap. The
 * firmware's Mbed TLS takes them as MBEDTLS_PSA_DRIVER_GET_ENTROPY,
 * MBEDTLS_PLATFORM_MS_TIME_ALT and MBEDTLS_PLATFORM_GMTIME_R_ALT
 * (firmware/config). A firmware with TLS links it.
 */
#include <mbedtls/platform.h>
#include <mbedtls/platform_time.h>
#include <mbedtls/platform_util.h>
#include <time.h>
#include <psa/crypto.h>

#include "iotc_pal_freertos.h"

/* Mbed TLS's entropy: the firmware's source, taken as full entropy. */
int mbedtls_platform_get_entropy(psa_driver_get_entropy_flags_t flags, size_t *estimate_bits,
                                 unsigned char *output, size_t output_size)
{
    (void)flags;
    if (!iotc_pal_freertos_entropy(output, output_size)) {
        return PSA_ERROR_INSUFFICIENT_ENTROPY;
    }
    *estimate_bits = 8U * output_size;
    return 0;
}

mbedtls_ms_time_t mbedtls_ms_time(void)
{
    return (mbedtls_ms_time_t)iotc_pal_freertos_ms64();
}

/* A certificate's dates: newlib's gmtime_r() fills the caller's struct tm,
 * where its gmtime() would allocate one. */
struct tm *mbedtls_platform_gmtime_r(const mbedtls_time_t *tt, struct tm *tm_buf)
{
    time_t t = (time_t)*tt;

    return gmtime_r(&t, tm_buf);
}
