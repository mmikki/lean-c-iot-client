/* Spike: changes to TF-PSA-Crypto 1.1's default configuration. */

/* The IDevID key is a PSA built-in key (driver/iotc_p11_driver.h). */
#define MBEDTLS_PSA_CRYPTO_BUILTIN_KEYS

/* Counting calloc/free, to measure Mbed TLS's heap (src/heap.c, MEM-1). */
#define MBEDTLS_PLATFORM_MEMORY
