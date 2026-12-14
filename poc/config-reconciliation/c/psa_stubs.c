/* For the PoC's builds against the client's Mbed TLS only (psa_check.c, the
 * replay in fw/): the client's build dispatches to its PKCS#11 token
 * driver (src/identity) and asks the platform for built-in keys. Never
 * reached here, as no key is the token's or built in. */
#include <psa/crypto.h>

psa_status_t iotc_p11_opaque_get_builtin_key(psa_drv_slot_number_t slot_number, psa_key_attributes_t *attributes,
                                             uint8_t *key_buffer, size_t key_buffer_size,
                                             size_t *key_buffer_length);
psa_status_t iotc_p11_opaque_export_public_key(const psa_key_attributes_t *attributes, const uint8_t *key_buffer,
                                               size_t key_buffer_size, uint8_t *data, size_t data_size,
                                               size_t *data_length);
psa_status_t iotc_p11_opaque_sign_hash(const psa_key_attributes_t *attributes, const uint8_t *key_buffer,
                                       size_t key_buffer_size, psa_algorithm_t alg, const uint8_t *hash,
                                       size_t hash_length, uint8_t *signature, size_t signature_size,
                                       size_t *signature_length);
size_t iotc_p11_opaque_key_buffer_size(const psa_key_attributes_t *attributes);

psa_status_t iotc_p11_opaque_get_builtin_key(psa_drv_slot_number_t slot_number, psa_key_attributes_t *attributes,
                                             uint8_t *key_buffer, size_t key_buffer_size,
                                             size_t *key_buffer_length)
{
    (void)slot_number, (void)attributes, (void)key_buffer, (void)key_buffer_size, (void)key_buffer_length;
    return PSA_ERROR_NOT_SUPPORTED;
}

psa_status_t iotc_p11_opaque_export_public_key(const psa_key_attributes_t *attributes, const uint8_t *key_buffer,
                                               size_t key_buffer_size, uint8_t *data, size_t data_size,
                                               size_t *data_length)
{
    (void)attributes, (void)key_buffer, (void)key_buffer_size, (void)data, (void)data_size, (void)data_length;
    return PSA_ERROR_NOT_SUPPORTED;
}

psa_status_t iotc_p11_opaque_sign_hash(const psa_key_attributes_t *attributes, const uint8_t *key_buffer,
                                       size_t key_buffer_size, psa_algorithm_t alg, const uint8_t *hash,
                                       size_t hash_length, uint8_t *signature, size_t signature_size,
                                       size_t *signature_length)
{
    (void)attributes, (void)key_buffer, (void)key_buffer_size, (void)alg, (void)hash, (void)hash_length;
    (void)signature, (void)signature_size, (void)signature_length;
    return PSA_ERROR_NOT_SUPPORTED;
}

size_t iotc_p11_opaque_key_buffer_size(const psa_key_attributes_t *attributes)
{
    (void)attributes;
    return 0;
}

psa_status_t mbedtls_psa_platform_get_builtin_key(mbedtls_svc_key_id_t key_id, psa_key_lifetime_t *lifetime,
                                                  psa_drv_slot_number_t *slot_number)
{
    (void)key_id, (void)lifetime, (void)slot_number;
    return PSA_ERROR_DOES_NOT_EXIST;
}

