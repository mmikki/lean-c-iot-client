/* SHA-256 and the example licence verifier, on PSA Crypto. */
#include "recon_psa.h"

#include <string.h>

#include "recon_cbor.h"

void recon_psa_hash(void *ctx, const uint8_t *data, size_t len, uint8_t *out)
{
    uint8_t full[PSA_HASH_LENGTH(PSA_ALG_SHA_256)];
    size_t n = 0;
    (void)ctx;
    if (psa_hash_compute(PSA_ALG_SHA_256, data, len, full, sizeof full, &n) != PSA_SUCCESS) {
        memset(full, 0, sizeof full);   /* no content matches it, so nothing is taken for another */
    }
    memcpy(out, full, RECON_HASH_BYTES);
}

psa_status_t recon_psa_licensing(recon_psa_licensing_t *lic, const uint8_t *point, size_t len)
{
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_VERIFY_MESSAGE);
    psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    return psa_import_key(&a, point, len, &lic->key);
}

static bool text_is(recon_span_t t, const char *s)
{
    return t.len == strlen(s) && memcmp(t.p, s, t.len) == 0;
}

recon_result_t recon_psa_verify(void *ctx, const uint8_t *licence, size_t len, const char *serial,
                                const char *domain, uint64_t now, uint8_t *id, size_t cap, size_t *id_len)
{
    const recon_psa_licensing_t *lic = ctx;
    recon_span_t outer = {licence, len}, v, body, sig, t, domains;
    if (!recon_cbor_check(licence, len) || !recon_cbor_get(outer, "body", &v)
        || !recon_cbor_bytes(v, RECON_CBOR_BSTR, &body) || !recon_cbor_get(outer, "sig", &v)
        || !recon_cbor_bytes(v, RECON_CBOR_BSTR, &sig)) {
        return RECON_E_SIGNATURE;
    }
    if (psa_verify_message(lic->key, PSA_ALG_ECDSA(PSA_ALG_SHA_256), body.p, body.len, sig.p, sig.len)
        != PSA_SUCCESS) {
        return RECON_E_SIGNATURE;
    }
    /* Signed: the licensing server wrote it, so it is well formed, but
     * checked anyway, as everything read is. */
    recon_span_t b = body;
    uint64_t not_after, count;
    if (!recon_cbor_check(body.p, body.len) || !recon_cbor_get(b, "device", &v)
        || !recon_cbor_bytes(v, RECON_CBOR_TSTR, &t)) {
        return RECON_E_SIGNATURE;
    }
    if (!text_is(t, serial)) {
        return RECON_E_DEVICE;
    }
    if (!recon_cbor_get(b, "domains", &v) || !recon_cbor_array(v, &count, &domains)) {
        return RECON_E_SIGNATURE;
    }
    bool listed = false;
    for (uint64_t i = 0; i < count && !listed; i++) {
        listed = recon_cbor_bytes(domains, RECON_CBOR_TSTR, &t) && text_is(t, domain);
        if (!recon_cbor_next(&domains)) {
            break;
        }
    }
    if (!listed) {
        return RECON_E_DOMAIN;
    }
    if (!recon_cbor_get(b, "not_after", &v) || !recon_cbor_uint(v, &not_after)) {
        return RECON_E_SIGNATURE;
    }
    if (now > not_after) {
        return RECON_E_EXPIRED;
    }
    if (!recon_cbor_get(b, "id", &v) || !recon_cbor_bytes(v, RECON_CBOR_TSTR, &t)) {
        return RECON_E_SIGNATURE;
    }
    memcpy(id, t.p, t.len < cap ? t.len : cap);
    *id_len = t.len;
    return RECON_OK;
}
