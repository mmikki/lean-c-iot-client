/*
 * PoC-1, part 3: TF-PSA-Crypto's configuration for the FreeRTOS firmware.
 * The same changes as on Linux (../../config/tf-psa-crypto-user.h), and what a
 * board without files, a clock or an OS entropy source needs.
 */

/* The IDevID key is a PSA built-in key (driver/iotc_p11_driver.h). */
#define MBEDTLS_PSA_CRYPTO_BUILTIN_KEYS

/* Mutexes on FreeRTOS (threading_alt.h, fw_platform.c). */
#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_ALT

/* Entropy from mbedtls_platform_get_entropy() (fw_platform.c: TEST ONLY). */
#undef MBEDTLS_PSA_BUILTIN_GET_ENTROPY
#define MBEDTLS_PSA_DRIVER_GET_ENTROPY

/* Counting calloc/free, to measure Mbed TLS's heap (fw_platform.c). */
#define MBEDTLS_PLATFORM_MEMORY

/* No file system, and no persistent keys: the key is in the token. */
#undef MBEDTLS_FS_IO
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_PSA_ITS_FILE_C

/* No wall clock: certificate validity is not checked (requirements, TLS-8,
 * is open). */
#undef MBEDTLS_HAVE_TIME
#undef MBEDTLS_HAVE_TIME_DATE
