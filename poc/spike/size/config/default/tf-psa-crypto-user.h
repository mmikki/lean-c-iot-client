/* Code-size build: config/default, with what a board without files or an OS
 * entropy source needs (as PoC-1's firmware). */
#include "../../../config/default/tf-psa-crypto-user.h"

/* Entropy from the platform (size/stubs.c; on a device, its TRNG). */
#undef MBEDTLS_PSA_BUILTIN_GET_ENTROPY
#define MBEDTLS_PSA_DRIVER_GET_ENTROPY

/* No file system, and no persistent keys: the key is in the token. */
#undef MBEDTLS_FS_IO
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_PSA_ITS_FILE_C

/* x86 instructions. */
#undef MBEDTLS_AESNI_C
#undef MBEDTLS_AESCE_C

/* The clock: the platform's (size/stubs.c). */
#define MBEDTLS_PLATFORM_MS_TIME_ALT
