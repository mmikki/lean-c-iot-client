/*
 * PoC-1, part 3: Mbed TLS 3.6's configuration for the FreeRTOS firmware,
 * with corePKCS11 as the token. The same changes as on Linux
 * (../../config/mbedtls-3.6-user.h), and what a board without files, a
 * clock or an OS entropy source needs.
 */

/* TLS uses PSA, so the PSA-wrapped token key works in TLS 1.2 too. */
#define MBEDTLS_USE_PSA_CRYPTO

/* The IDevID key is a PSA built-in key (driver/iotc_p11_driver.h). */
#define MBEDTLS_PSA_CRYPTO_BUILTIN_KEYS

/* AWS IoT Core doesn't support session tickets (requirements, TLS-10). */
#undef MBEDTLS_SSL_SESSION_TICKETS

/* Mutexes on FreeRTOS (threading_alt.h, fw_platform.c). corePKCS11 needs
 * them too. */
#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_ALT

/* Entropy from mbedtls_hardware_poll() (fw_platform.c: TEST ONLY), for
 * PSA's RNG and corePKCS11's own CTR_DRBG. */
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT

/* Counting calloc/free, to measure Mbed TLS's heap (fw_platform.c). */
#define MBEDTLS_PLATFORM_MEMORY

/* No file system, and no persistent keys. */
#undef MBEDTLS_FS_IO
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_PSA_ITS_FILE_C

/* No wall clock: certificate validity is not checked (requirements, TLS-8,
 * is open). */
#undef MBEDTLS_HAVE_TIME
#undef MBEDTLS_HAVE_TIME_DATE

/* POSIX sockets and timers: not on FreeRTOS. */
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C

/* A client: no server, no DTLS, no debug output. */
#undef MBEDTLS_SSL_SRV_C
#undef MBEDTLS_SSL_CACHE_C
#undef MBEDTLS_SSL_COOKIE_C
#undef MBEDTLS_SSL_TICKET_C
#undef MBEDTLS_SSL_PROTO_DTLS
#undef MBEDTLS_SSL_DTLS_ANTI_REPLAY
#undef MBEDTLS_SSL_DTLS_HELLO_VERIFY
#undef MBEDTLS_SSL_DTLS_CLIENT_PORT_REUSE
#undef MBEDTLS_SSL_DTLS_CONNECTION_ID
#undef MBEDTLS_DEBUG_C
