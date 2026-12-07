/* PoC-1: changes to Mbed TLS 4's default TLS configuration. */

/* AWS IoT Core doesn't support session tickets (requirements, TLS-10). */
#undef MBEDTLS_SSL_SESSION_TICKETS
