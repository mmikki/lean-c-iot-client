/*
 * A PSA opaque driver whose key lives in a PKCS#11 token (D-5; PoC-1's).
 *
 * The IDevID's private key is a PSA built-in key: it already exists in the
 * token, so it is never imported or generated through PSA, and Mbed TLS
 * sees only a key ID. Its lifetime is read-only (ID-4) and its location
 * this driver's, so every operation on it comes here.
 *
 * TF-PSA-Crypto includes this header from its generated dispatch layer,
 * through the driver description that patches/ adds (UP-5): keep its name.
 */
#ifndef IOTC_P11_DRIVER_H
#define IOTC_P11_DRIVER_H

#if defined(IOTC_P11_DRIVER_ENABLED)

#ifndef PSA_CRYPTO_ACCELERATOR_DRIVER_PRESENT
#define PSA_CRYPTO_ACCELERATOR_DRIVER_PRESENT
#endif

#include <psa/crypto.h>
#include <stddef.h>
#include <stdint.h>

/* A vendor location (bit 23 set), outside the ranges that Mbed TLS and the
 * PSA specification reserve. */
#define IOTC_P11_LOCATION ((psa_key_location_t)0x800c11)

/* The IDevID's key ID, in the range reserved for built-in keys, and its
 * slot, the only one. */
#define IOTC_P11_IDEVID_KEY_ID ((psa_key_id_t)MBEDTLS_PSA_KEY_ID_BUILTIN_MIN)
#define IOTC_P11_IDEVID_SLOT ((psa_drv_slot_number_t)1)

/* Entry points generated from the driver description. */
psa_status_t iotc_p11_opaque_get_builtin_key(psa_drv_slot_number_t slot_number, psa_key_attributes_t *attributes,
                                             uint8_t *key_buffer, size_t key_buffer_size,
                                             size_t *key_buffer_length);
psa_status_t iotc_p11_opaque_export_public_key(const psa_key_attributes_t *attributes, const uint8_t *key_buffer,
                                               size_t key_buffer_size, uint8_t *data, size_t data_size,
                                               size_t *data_length);

/* Entry points the patch adds to the dispatch templates by hand. */
psa_status_t iotc_p11_opaque_sign_hash(const psa_key_attributes_t *attributes, const uint8_t *key_buffer,
                                       size_t key_buffer_size, psa_algorithm_t alg, const uint8_t *hash,
                                       size_t hash_length, uint8_t *signature, size_t signature_size,
                                       size_t *signature_length);
size_t iotc_p11_opaque_key_buffer_size(const psa_key_attributes_t *attributes);

#endif /* IOTC_P11_DRIVER_ENABLED */

#endif /* IOTC_P11_DRIVER_H */
