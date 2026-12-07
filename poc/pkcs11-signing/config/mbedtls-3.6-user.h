/* PoC-1: changes to Mbed TLS 3.6's default configuration.
 * Size is not the point here: the spike makes a minimal configuration. */

/* TLS uses PSA, so the PSA-wrapped token key works in TLS 1.2 too. */
#define MBEDTLS_USE_PSA_CRYPTO

/* The IDevID key is a PSA built-in key (driver/iotc_p11_driver.h). */
#define MBEDTLS_PSA_CRYPTO_BUILTIN_KEYS

/* AWS IoT Core doesn't support session tickets (requirements, TLS-10). */
#undef MBEDTLS_SSL_SESSION_TICKETS

/* R-9: the threaded builds (build/3.6-mt), as an RTOS build would be. */
#if defined(POC_THREADING)
#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_PTHREAD
#endif
