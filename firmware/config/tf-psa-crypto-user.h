/* The firmware's TF-PSA-Crypto: src/tls/config/trim on a device, where the
 * PAL gives PSA its entropy and Mbed TLS its millisecond clock. */
#include "../../src/tls/config/trim/tf-psa-crypto-user.h"
#undef MBEDTLS_PSA_BUILTIN_GET_ENTROPY
#define MBEDTLS_PSA_DRIVER_GET_ENTROPY
#define MBEDTLS_PLATFORM_MS_TIME_ALT
/* newlib's gmtime() takes its struct tm from the C heap, which the
 * firmware hasn't: its gmtime_r() instead (pal/freertos/mbedtls_hooks.c). */
#define MBEDTLS_PLATFORM_GMTIME_R_ALT
#undef MBEDTLS_AESNI_C
#undef MBEDTLS_AESCE_C
