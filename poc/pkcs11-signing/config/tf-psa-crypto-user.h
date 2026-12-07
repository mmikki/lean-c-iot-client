/* PoC-1: changes to TF-PSA-Crypto's default configuration. */

/* The IDevID key is a PSA built-in key (driver/iotc_p11_driver.h). */
#define MBEDTLS_PSA_CRYPTO_BUILTIN_KEYS
