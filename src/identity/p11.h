/*
 * The identity's PKCS#11 side (ID-1; from the spike's p11.c): a read-only
 * session on the token (ID-4), the IDevID's key and certificates found by
 * label (ID-9), and signatures in the token (ID-3). The key never leaves
 * it. One token session per program (src/core/identity.h).
 */
#ifndef IOTC_P11_H
#define IOTC_P11_H

#include <stddef.h>
#include <stdint.h>

#include "iotc/iotc.h"

/* What the token holds for the TLS handshake: the IDevID, then the CA
 * certificates stored with it (ID-6), each in an allocation of its own
 * size from Mbed TLS's pool. */
typedef struct {
    uint8_t *der[1 + IOTC_ID_CA_MAX];
    size_t len[1 + IOTC_ID_CA_MAX];
    uint8_t n;
} iotc_p11_certs_t;

/* Open the token with the PKCS#11 library's functions (pal_pkcs11()), log
 * in if it needs a PIN (Q-9), and read the certificates. IOTC_ID_OK, or what
 * failed, with the token's CK_RV in *rv. */
iotc_id_check_t iotc_p11_open(void *functions, const iotc_identity_config_t *cfg, iotc_p11_certs_t *certs,
                              uint32_t *rv);

/* ECDSA over a hash with the token's key (CKM_ECDSA): r || s, as PSA
 * wants it. 0, or -1. */
int iotc_p11_sign(const uint8_t *hash, size_t hash_len, uint8_t *sig, size_t sig_size, size_t *sig_len);

/* Close the session, and free the certificates. Safe when not open. */
void iotc_p11_close(iotc_p11_certs_t *certs);

/* The key's public half, for the PSA driver: its curve's size in bits, and
 * the uncompressed point 0x04 || X || Y. Set from the IDevID, which the
 * identity checks the key against. */
#define IOTC_P11_POINT_MAX 97   /* P-384 */
void iotc_p11_set_public_key(size_t bits, const uint8_t *point, size_t len);
size_t iotc_p11_key_bits(void);
const uint8_t *iotc_p11_point(size_t *len);

#endif /* IOTC_P11_H */
