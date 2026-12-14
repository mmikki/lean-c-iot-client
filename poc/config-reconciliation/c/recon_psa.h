/* The device's hooks on Mbed TLS's PSA Crypto, which the client links for
 * TLS already: SHA-256, and the example of the integrator's licence
 * verifier, on ECDSA P-256 (the draft, 2.8). */
#ifndef RECON_PSA_H
#define RECON_PSA_H

#include <psa/crypto.h>

#include "recon_device.h"

/* The hash hook: SHA-256, cut to RECON_HASH_BYTES. */
void recon_psa_hash(void *ctx, const uint8_t *data, size_t len, uint8_t *out);

/* The example verifier. ctx is a recon_psa_licensing_t: the licensing
 * server's public key, imported for PSA_ALG_ECDSA(PSA_ALG_SHA_256).
 *
 * A licence is deterministic CBOR: {"sig": r || s, 64 bytes, "body":
 * bstr}, the body {"id": tstr, "device": tstr, "domains": [tstr],
 * "not_after": uint}, signed by the licensing server. */
typedef struct {
    psa_key_id_t key;
} recon_psa_licensing_t;

recon_result_t recon_psa_verify(void *ctx, const uint8_t *licence, size_t len, const char *serial,
                                 const char *domain, uint64_t now, uint8_t *id, size_t cap, size_t *id_len);

/* Imports the licensing server's public key, an uncompressed P-256 point
 * of 65 bytes. */
psa_status_t recon_psa_licensing(recon_psa_licensing_t *lic, const uint8_t *point, size_t len);

#endif
