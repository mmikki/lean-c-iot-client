/*
 * The default Mbed TLS configuration (architecture, D-15; from the spike's
 * config/trim): a TLS 1.2 and 1.3 client with ECDHE-ECDSA on P-256 and
 * AES-128-GCM, and nothing else (MEM-1, MEM-2). The crypto side is in
 * tf-psa-crypto-user.h. Unit tests build ../test, which adds a server.
 */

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

/* Records: 16 KiB in, the largest a server may send, or 4 KiB for a server
 * known to keep to the 2 KiB asked for (R-3). A whole handshake message,
 * such as the server's certificates, must fit too. 2 KiB out: the send queue's largest packet (2 KiB) goes in one
 * record. Mbed TLS doesn't fragment outgoing handshake messages, so the
 * client's Certificate message (the IDevID and its CA, with up to 5 bytes
 * per certificate and 8 of header) must fit too: 2,030 bytes of DER at most
 * with TLS 1.3. the identity checks it at start (ID-12). Larger certificates need a
 * larger buffer (spike, finding 7; architecture, R-13). */
#ifdef IOTC_TLS_SMALL_RECORDS   /* the CMake option (TLS-9; docs/memory.md, section 3) */
#define MBEDTLS_SSL_IN_CONTENT_LEN 4096
#else
#define MBEDTLS_SSL_IN_CONTENT_LEN 16384
#endif
#define MBEDTLS_SSL_OUT_CONTENT_LEN 2048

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
