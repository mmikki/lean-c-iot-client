/*
 * The TLS side's internals: Mbed TLS's memory (MEM-3), and what the
 * identity (src/identity/identity.c) and the TLS transport
 * (transport_tls.c) share. Both keep their state static: one of each per
 * program (src/core/identity.h).
 */
#ifndef IOTC_TLS_H
#define IOTC_TLS_H

#include <mbedtls/ssl.h>

/* Give Mbed TLS its fixed pool, IOTC_TLS_POOL bytes, before its first use.
 * Once per program: later calls do nothing. */
void iotc_tls_pool_init(void);

/* Set by the TLS transport: frees its Mbed TLS state. The identity calls it
 * before it closes PSA, which the state's keys live in, and the transport
 * sets it up again after the identity is open. NULL until then. */
extern void (*iotc_tls_release)(void);

/* The open identity's certificate chain and key, for a TLS configuration:
 * Mbed TLS's mbedtls_ssl_conf_own_cert(), or -1 if no identity is open. */
int iotc_identity_own_cert(mbedtls_ssl_config *conf);

#endif /* IOTC_TLS_H */
