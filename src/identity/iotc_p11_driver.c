/*
 * The PSA opaque driver over the token: iotc_p11_driver.h describes it.
 *
 * The token may itself be a software token on this Mbed TLS, as in QEMU
 * (Q-2): a signature then re-enters the PSA core from inside the driver.
 * PoC-1 showed that this works, as long as the driver calls no PSA function
 * where the core holds its key slot lock: get_builtin_key (R-9).
 */
#include "iotc_p11_driver.h"

#include <string.h>

#include "p11.h"

/* Which built-in key IDs exist, and where: Mbed TLS asks when one is first
 * used. */
psa_status_t mbedtls_psa_platform_get_builtin_key(mbedtls_svc_key_id_t key_id, psa_key_lifetime_t *lifetime,
                                                  psa_drv_slot_number_t *slot_number);
psa_status_t mbedtls_psa_platform_get_builtin_key(mbedtls_svc_key_id_t key_id, psa_key_lifetime_t *lifetime,
                                                  psa_drv_slot_number_t *slot_number)
{
    if (MBEDTLS_SVC_KEY_ID_GET_KEY_ID(key_id) != IOTC_P11_IDEVID_KEY_ID) {
        return PSA_ERROR_DOES_NOT_EXIST;
    }
    /* Read-only: the IDevID can't be changed or destroyed (ID-4). */
    *lifetime = PSA_KEY_LIFETIME_FROM_PERSISTENCE_AND_LOCATION(PSA_KEY_PERSISTENCE_READ_ONLY, IOTC_P11_LOCATION);
    *slot_number = IOTC_P11_IDEVID_SLOT;
    return PSA_SUCCESS;
}

psa_status_t iotc_p11_opaque_get_builtin_key(psa_drv_slot_number_t slot_number, psa_key_attributes_t *attributes,
                                             uint8_t *key_buffer, size_t key_buffer_size,
                                             size_t *key_buffer_length)
{
    size_t bits = iotc_p11_key_bits();

    if (slot_number != IOTC_P11_IDEVID_SLOT || bits == 0U) {
        return PSA_ERROR_DOES_NOT_EXIST;
    }
    psa_set_key_type(attributes, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(attributes, bits);
    /* Signing only: the key can't leave the token anyway. Randomized ECDSA
     * is what PKCS#11's CKM_ECDSA does. */
    psa_set_key_usage_flags(attributes, PSA_KEY_USAGE_SIGN_HASH);
    psa_set_key_algorithm(attributes, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));
    /* The key's material, as far as PSA knows, is its slot number. */
    if (key_buffer_size < sizeof(slot_number)) {
        return PSA_ERROR_BUFFER_TOO_SMALL;
    }
    memcpy(key_buffer, &slot_number, sizeof(slot_number));
    *key_buffer_length = sizeof(slot_number);
    return PSA_SUCCESS;
}

size_t iotc_p11_opaque_key_buffer_size(const psa_key_attributes_t *attributes)
{
    (void)attributes;
    return sizeof(psa_drv_slot_number_t);
}

psa_status_t iotc_p11_opaque_export_public_key(const psa_key_attributes_t *attributes, const uint8_t *key_buffer,
                                               size_t key_buffer_size, uint8_t *data, size_t data_size,
                                               size_t *data_length)
{
    size_t len;
    const uint8_t *point = iotc_p11_point(&len);

    (void)attributes;
    (void)key_buffer;
    (void)key_buffer_size;
    if (len == 0U) {
        return PSA_ERROR_DOES_NOT_EXIST;
    }
    if (data_size < len) {
        return PSA_ERROR_BUFFER_TOO_SMALL;
    }
    memcpy(data, point, len);
    *data_length = len;
    return PSA_SUCCESS;
}

psa_status_t iotc_p11_opaque_sign_hash(const psa_key_attributes_t *attributes, const uint8_t *key_buffer,
                                       size_t key_buffer_size, psa_algorithm_t alg, const uint8_t *hash,
                                       size_t hash_length, uint8_t *signature, size_t signature_size,
                                       size_t *signature_length)
{
    (void)attributes;
    (void)key_buffer;
    (void)key_buffer_size;
    if (!PSA_ALG_IS_RANDOMIZED_ECDSA(alg)) {
        return PSA_ERROR_NOT_SUPPORTED;
    }
    if (iotc_p11_sign(hash, hash_length, signature, signature_size, signature_length) != 0) {
        return PSA_ERROR_HARDWARE_FAILURE;
    }
    return PSA_SUCCESS;
}
