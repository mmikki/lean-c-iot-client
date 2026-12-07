/*
 * PoC-1: a PSA opaque driver whose key lives in a PKCS#11 token.
 * See iotc_p11_driver.h.
 */
#include "iotc_p11_driver.h"

#include <stdlib.h>
#include <string.h>

#include "p11.h"

static int signing;

int iotc_p11_driver_signing(void)
{
    return signing;
}

/* Which built-in key IDs exist, and where they live. Mbed TLS calls this
 * when a key ID in the built-in range is first used. */
psa_status_t mbedtls_psa_platform_get_builtin_key(
    mbedtls_svc_key_id_t key_id, psa_key_lifetime_t *lifetime,
    psa_drv_slot_number_t *slot_number)
{
    if (MBEDTLS_SVC_KEY_ID_GET_KEY_ID(key_id) != IOTC_P11_IDEVID_KEY_ID) {
        return PSA_ERROR_DOES_NOT_EXIST;
    }
    /* Read-only: the IDevID can't be changed or destroyed (ID-4). */
    *lifetime = PSA_KEY_LIFETIME_FROM_PERSISTENCE_AND_LOCATION(
        PSA_KEY_PERSISTENCE_READ_ONLY, IOTC_P11_LOCATION);
    *slot_number = IOTC_P11_IDEVID_SLOT;
    return PSA_SUCCESS;
}

psa_status_t iotc_p11_opaque_get_builtin_key(
    psa_drv_slot_number_t slot_number, psa_key_attributes_t *attributes,
    uint8_t *key_buffer, size_t key_buffer_size, size_t *key_buffer_length)
{
    const p11_identity_t *id = p11_driver_identity();

    if (slot_number != IOTC_P11_IDEVID_SLOT || id == NULL || id->bits == 0) {
        return PSA_ERROR_DOES_NOT_EXIST;
    }
#if defined(POC_HAZARD_HOOKS)
    /* R-9 test only: call the PSA API from here, where the PSA core holds
     * its key slot mutex. In a threaded build this deadlocks, which is why
     * the driver must not do it (README, R-9). */
    if (getenv("POC_HAZARD_PSA_IN_GET_BUILTIN_KEY") != NULL) {
        psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
        (void) psa_get_key_attributes(mbedtls_svc_key_id_make(0, 1), &a);
        psa_reset_key_attributes(&a);
    }
#endif
    psa_set_key_type(attributes, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(attributes, id->bits);
    /* Signing only. No export: the key cannot leave the token anyway. */
    psa_set_key_usage_flags(attributes, PSA_KEY_USAGE_SIGN_HASH);
    /* Randomized ECDSA is what PKCS#11's CKM_ECDSA does. */
    psa_set_key_algorithm(attributes, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));

    /* The key's "material", as far as PSA knows, is just its slot number. */
    if (key_buffer_size < sizeof(slot_number)) {
        return PSA_ERROR_BUFFER_TOO_SMALL;
    }
    memcpy(key_buffer, &slot_number, sizeof(slot_number));
    *key_buffer_length = sizeof(slot_number);
    return PSA_SUCCESS;
}

size_t iotc_p11_opaque_key_buffer_size(const psa_key_attributes_t *attributes)
{
    (void) attributes;
    return sizeof(psa_drv_slot_number_t);
}

psa_status_t iotc_p11_opaque_export_public_key(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size,
    uint8_t *data, size_t data_size, size_t *data_length)
{
    const p11_identity_t *id = p11_driver_identity();

    (void) attributes;
    (void) key_buffer;
    (void) key_buffer_size;
    if (id == NULL || id->point_len == 0) {
        return PSA_ERROR_DOES_NOT_EXIST;
    }
    if (data_size < id->point_len) {
        return PSA_ERROR_BUFFER_TOO_SMALL;
    }
    memcpy(data, id->point, id->point_len);
    *data_length = id->point_len;
    return PSA_SUCCESS;
}

psa_status_t iotc_p11_opaque_sign_hash(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size,
    psa_algorithm_t alg, const uint8_t *hash, size_t hash_length,
    uint8_t *signature, size_t signature_size, size_t *signature_length)
{
    p11_identity_t *id = p11_driver_identity();

    (void) attributes;
    (void) key_buffer;
    (void) key_buffer_size;
    if (id == NULL) {
        return PSA_ERROR_DOES_NOT_EXIST;
    }
    if (!PSA_ALG_IS_RANDOMIZED_ECDSA(alg)) {
        return PSA_ERROR_NOT_SUPPORTED;
    }
    signing = 1;
    if (p11_sign(id, hash, hash_length, signature, signature_size, signature_length) != 0) {
        signing = 0;
        return PSA_ERROR_HARDWARE_FAILURE;
    }
    signing = 0;
    return PSA_SUCCESS;
}
