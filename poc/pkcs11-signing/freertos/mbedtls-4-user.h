/*
 * PoC-1, part 3: Mbed TLS 4's TLS configuration for the FreeRTOS firmware.
 * A TLS client only: the sockets are FreeRTOS-Plus-TCP's.
 */

/* AWS IoT Core doesn't support session tickets (requirements, TLS-10). */
#undef MBEDTLS_SSL_SESSION_TICKETS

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
