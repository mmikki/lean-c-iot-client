/* Spike: changes to Mbed TLS 4.1's default TLS configuration, for
 * comparison. The trimmed one is in ../trim. */

/* AWS IoT Core doesn't support session tickets (requirements, TLS-10). */
#undef MBEDTLS_SSL_SESSION_TICKETS
