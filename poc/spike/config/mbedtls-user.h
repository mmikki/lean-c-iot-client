/* Spike: changes to Mbed TLS 4.1's default TLS configuration. A trimmed
 * configuration for MEM-2 is a later milestone (README). */

/* AWS IoT Core doesn't support session tickets (requirements, TLS-10). */
#undef MBEDTLS_SSL_SESSION_TICKETS
