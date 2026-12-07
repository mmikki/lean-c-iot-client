/*
 * Spike: the device identity and the TLS configuration, made once at start
 * and kept for every connection (architecture, section 6).
 *
 * The IDevID's private key stays in the PKCS#11 token. Mbed TLS sees it as
 * a PSA built-in key, which PoC-1's opaque driver signs with through the
 * token (D-5). The certificate and its issuing CA are read from the token
 * and sent in the handshake (ID-6).
 */
#ifndef SPIKE_IDENTITY_H
#define SPIKE_IDENTITY_H

#include <stddef.h>

#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#include "p11.h"

typedef struct {
    const char *module;       /* the token's PKCS#11 library */
    const char *token;        /* token label; NULL: the first slot */
    const char *key;          /* key label, and by default the certificate's */
    const char *pin;          /* NULL if the token needs no login */
    const unsigned char *ca;  /* trust anchors, PEM, NUL-terminated */
    size_t ca_len;            /* including the NUL */
    const char *tls_max;      /* "1.2" or "1.3": the highest version offered */
    uint32_t ecc_max_ops;     /* restartable ECC: basic ECC operations per
                               * handshake step; 0: no limit. Needs
                               * MBEDTLS_ECP_RESTARTABLE (config/trim-restartable) */
} identity_config_t;

typedef struct {
    p11_identity_t p11;
    mbedtls_x509_crt ca, own;
    mbedtls_pk_context pk;
    mbedtls_ssl_config conf;
} identity_t;

/* Open the token and build the TLS configuration. Returns 0, or -1 after
 * logging why. */
int identity_open(identity_t *id, const identity_config_t *cfg);

void identity_close(identity_t *id);

#endif /* SPIKE_IDENTITY_H */
