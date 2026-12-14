/* For the PoC's tests only (test_c_psa.py): runs recon_psa.c's hash and
 * verifier on the host, against Mbed TLS's PSA Crypto.
 *
 *   psa_check hash <hex>
 *   psa_check verify <point hex> <licence hex> <serial> <domain> <now>
 *
 * prints the hash's hex, or the verifier's result and the licence ID. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recon_psa.h"

/* The client's Mbed TLS build dispatches to its PKCS#11 token driver
 * (src/identity): never reached here, as no key is the token's. */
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

static size_t unhex(const char *s, uint8_t *out, size_t cap)
{
    size_t n = strlen(s) / 2;
    if (n > cap) {
        exit(2);
    }
    for (size_t i = 0; i < n; i++) {
        unsigned b;
        if (sscanf(s + 2 * i, "%2x", &b) != 1) {
            exit(2);
        }
        out[i] = (uint8_t)b;
    }
    return n;
}

int main(int argc, char **argv)
{
    static uint8_t data[8192];
    if (psa_crypto_init() != PSA_SUCCESS) {
        return 3;
    }
    if (argc == 3 && strcmp(argv[1], "hash") == 0) {
        uint8_t out[RECON_HASH_BYTES];
        recon_psa_hash(NULL, data, unhex(argv[2], data, sizeof data), out);
        for (size_t i = 0; i < sizeof out; i++) {
            printf("%02x", out[i]);
        }
        printf("\n");
        return 0;
    }
    if (argc == 7 && strcmp(argv[1], "verify") == 0) {
        uint8_t point[65];
        recon_psa_licensing_t lic;
        if (recon_psa_licensing(&lic, point, unhex(argv[2], point, sizeof point)) != PSA_SUCCESS) {
            return 4;
        }
        size_t len = unhex(argv[3], data, sizeof data);
        uint8_t id[RECON_LICENCE_ID_BYTES];
        size_t id_len = 0;
        recon_result_t r = recon_psa_verify(&lic, data, len, argv[4], argv[5], strtoull(argv[6], NULL, 10), id,
                                            sizeof id, &id_len);
        printf("%d %.*s\n", (int)r, (int)(id_len < sizeof id ? id_len : sizeof id), (const char *)id);
        return 0;
    }
    return 2;
}
