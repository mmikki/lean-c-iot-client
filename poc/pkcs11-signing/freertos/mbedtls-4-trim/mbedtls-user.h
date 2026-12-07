/*
 * fw-4.1-trim: the firmware's TLS configuration (../mbedtls-4), then the
 * spike's trimmed one, to measure its heap and stack on a Cortex-M
 * (poc/spike, MEM-1). From here on a copy of poc/spike/config/trim/
 * mbedtls-user.h as of commit 4fb072c, kept as PoC-1 measured it: the spike
 * now measures its own client and configuration (poc/spike/freertos).
 */
#include "../mbedtls-4/mbedtls-user.h"

/* AWS IoT Core doesn't support session tickets (requirements, TLS-10). */
#undef MBEDTLS_SSL_SESSION_TICKETS

/* The PAL has its own sockets and clock. */
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C

/* A client: no server, DTLS, session cache, debug output or renegotiation. */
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
#undef MBEDTLS_SSL_RENEGOTIATION
#undef MBEDTLS_SSL_CONTEXT_SERIALIZATION
#undef MBEDTLS_SSL_KEYING_MATERIAL_EXPORT
#undef MBEDTLS_SSL_ENCRYPT_THEN_MAC          /* CBC only; GCM doesn't use it */

/* Certificates only, ECDHE only: no PSK, no RSA key exchange. */
#undef MBEDTLS_KEY_EXCHANGE_ECDHE_PSK_ENABLED
#undef MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED
#undef MBEDTLS_KEY_EXCHANGE_PSK_ENABLED
#undef MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_PSK_ENABLED
#undef MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_PSK_EPHEMERAL_ENABLED

/* The suites the client offers: one for each version. */
#define MBEDTLS_SSL_CIPHERSUITES \
    MBEDTLS_TLS1_3_AES_128_GCM_SHA256, MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256

/* Records: 16 KiB in, as MEM-1 allows until smaller records are known to
 * work (R-3); 4 KiB out, more than the 2 KiB send queue's largest packet. */
#define MBEDTLS_SSL_IN_CONTENT_LEN 16384
#define MBEDTLS_SSL_OUT_CONTENT_LEN 4096

/* MBEDTLS_SSL_KEEP_PEER_CERTIFICATE stays: TLS 1.3 requires it
 * (mbedtls_check_config.h), so the server's chain is kept after the handshake. */

/* X.509: parse and verify certificates; nothing else. */
#undef MBEDTLS_PKCS7_C
#undef MBEDTLS_X509_CREATE_C
#undef MBEDTLS_X509_CRL_PARSE_C
#undef MBEDTLS_X509_CRT_WRITE_C
#undef MBEDTLS_X509_CSR_PARSE_C
#undef MBEDTLS_X509_CSR_WRITE_C
#undef MBEDTLS_X509_RSASSA_PSS_SUPPORT
#define MBEDTLS_X509_REMOVE_INFO

/* No error strings or version queries. */
#undef MBEDTLS_ERROR_C
#undef MBEDTLS_VERSION_C
#undef MBEDTLS_VERSION_FEATURES
