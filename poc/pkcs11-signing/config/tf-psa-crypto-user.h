/* PoC-1: changes to TF-PSA-Crypto's default configuration. */

/* The IDevID key is a PSA built-in key (driver/iotc_p11_driver.h). */
#define MBEDTLS_PSA_CRYPTO_BUILTIN_KEYS

/* R-9: the threaded builds (build/4-mt), as an RTOS build would be. */
#if defined(POC_THREADING)
#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_PTHREAD
#endif
