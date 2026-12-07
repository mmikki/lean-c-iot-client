/*
 * PoC-1: the device identity in a PKCS#11 token.
 *
 * Opens a read-only session (ID-4), finds the IDevID's private key and
 * certificate by label (ID-9), and signs with the key (ID-3). The key never
 * leaves the token.
 */
#ifndef POC_P11_H
#define POC_P11_H

#include <stddef.h>
#include <stdint.h>

#define P11_MAX_POINT 133 /* uncompressed P-521 point; P-256 needs 65 */

typedef struct {
    /* Read by p11_open(). */
    /* Each certificate in an allocation of its own size, from Mbed TLS's
     * allocator (mbedtls_calloc), freed by p11_close(). */
    uint8_t *cert;                    /* the IDevID certificate, DER */
    size_t cert_len;
    uint8_t *chain;                   /* the issuing CA certificate, DER; optional */
    size_t chain_len;
    uint8_t point[P11_MAX_POINT];     /* the public key, 0x04 || X || Y */
    size_t point_len;
    size_t bits;                      /* curve size: 256 or 384 */

    /* Measured by p11_sign() (EVT-4). */
    unsigned sign_count;
    uint64_t sign_us_last;
    uint64_t sign_us_max;
} p11_identity_t;

/* The objects' labels. Only key is required. */
typedef struct {
    const char *token;  /* NULL: the first slot with a token */
    const char *key;    /* the private key, and by default the other objects */
    const char *cert;   /* NULL: key */
    const char *ca;     /* the issuing CA certificate, optional; NULL: "<key>-ca" */
} p11_labels_t;

/* Load the PKCS#11 module, open a read-only session on the token, log in
 * with the PIN if the token needs one, and find the private key and the
 * certificates. The public key comes from the token's public key object
 * with the key's label; if the token has none, point_len stays 0 and the
 * caller must give the key from the certificate (p11_set_public_key).
 * Returns 0, or -1 after logging the reason. */
int p11_open(p11_identity_t *id, const char *module, const p11_labels_t *labels,
             const char *pin);

/* The public key, 0x04 || X || Y, when the token has no public key object. */
int p11_set_public_key(p11_identity_t *id, const uint8_t *point, size_t len);

/* ECDSA over a hash, in the token (CKM_ECDSA). The signature is r || s,
 * which is also PSA's format. Returns 0, or -1. */
int p11_sign(p11_identity_t *id, const uint8_t *hash, size_t hash_len,
             uint8_t *sig, size_t sig_size, size_t *sig_len);

void p11_close(p11_identity_t *id);

/* The identity the driver signs with: there is one per process. */
p11_identity_t *p11_driver_identity(void);

#endif /* POC_P11_H */
