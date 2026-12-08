/* The code-size build: src/tls/config/trim on a device, where the platform
 * gives PSA its entropy and Mbed TLS its millisecond clock. */
#include "../../../../src/tls/config/trim/tf-psa-crypto-user.h"
#undef MBEDTLS_PSA_BUILTIN_GET_ENTROPY
#define MBEDTLS_PSA_DRIVER_GET_ENTROPY
#define MBEDTLS_PLATFORM_MS_TIME_ALT
#undef MBEDTLS_AESNI_C
#undef MBEDTLS_AESCE_C
