/*
 * PoC-1: a PSA opaque driver whose key lives in a PKCS#11 token.
 *
 * The device's IDevID private key is a PSA "built-in" key: it already exists
 * in the token, so it is never imported or generated through PSA. Mbed TLS
 * sees only a key ID. Its lifetime is read-only (requirements, ID-4) and its
 * location is ours, so every operation on it is dispatched here.
 *
 * Mbed TLS includes this header from its generated dispatch layer, through
 * the driver description patches/iotc_p11_driver.json.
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

/* A vendor location (bit 23 set). Any value outside the ranges that Mbed
 * TLS and the PSA specification reserve would do. */
#define IOTC_P11_LOCATION ((psa_key_location_t) 0x800c11)

/* The IDevID's key ID, in the range reserved for built-in keys. */
#define IOTC_P11_IDEVID_KEY_ID ((psa_key_id_t) MBEDTLS_PSA_KEY_ID_BUILTIN_MIN)

/* The only slot: the IDevID. */
#define IOTC_P11_IDEVID_SLOT ((psa_drv_slot_number_t) 1)

/* Entry points generated from the driver description. */
psa_status_t iotc_p11_opaque_get_builtin_key(
    psa_drv_slot_number_t slot_number, psa_key_attributes_t *attributes,
    uint8_t *key_buffer, size_t key_buffer_size, size_t *key_buffer_length);

psa_status_t iotc_p11_opaque_export_public_key(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size,
    uint8_t *data, size_t data_size, size_t *data_length);

/* Entry points added to the dispatch template by hand (patches/). */
psa_status_t iotc_p11_opaque_sign_hash(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size,
    psa_algorithm_t alg, const uint8_t *hash, size_t hash_length,
    uint8_t *signature, size_t signature_size, size_t *signature_length);

size_t iotc_p11_opaque_key_buffer_size(const psa_key_attributes_t *attributes);

/* Nonzero while the driver's sign_hash is running. The R-9 tests use it to
 * show that the token signed from inside the PSA core's call. */
int iotc_p11_driver_signing(void);

#endif /* IOTC_P11_DRIVER_ENABLED */

#endif /* IOTC_P11_DRIVER_H */
