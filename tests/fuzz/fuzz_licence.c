/*
 * The example licence verifier (src/recon/recon_psa.c) under libFuzzer
 * (SEC-1): a technician's tool gives the device a licence, which is
 * untrusted until its signature is checked. The input is the licence.
 *
 * The fuzzer can't sign, so beyond the sanitizers it checks the promise
 * that matters: nothing it makes is taken. Every licence is refused as not
 * the licensing server's, and gives no ID. What the verifier reads after
 * the signature is test_recon_cbor.c's, with licences it signs. Seeds:
 * seeds_recon.py.
 */
#include <psa/crypto.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "recon_psa.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void fail(int line)
{
    fprintf(stderr, "fuzz_licence.c:%d: a promise broken\n", line);
    __builtin_trap();
}
#define check(ok) ((ok) ? (void)0 : fail(__LINE__))

/* The licensing server's key: one of the fuzzer's own, made once. */
static recon_psa_licensing_t *licensing(void)
{
    static recon_psa_licensing_t lic;
    static bool done;
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t key;
    uint8_t point[PSA_EXPORT_PUBLIC_KEY_MAX_SIZE];
    size_t len = 0;

    if (done) {
        return &lic;
    }
    check(psa_crypto_init() == PSA_SUCCESS);
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    check(psa_generate_key(&a, &key) == PSA_SUCCESS);
    check(psa_export_public_key(key, point, sizeof point, &len) == PSA_SUCCESS);
    check(recon_psa_licensing(&lic, point, len) == PSA_SUCCESS);
    psa_destroy_key(key);   /* the private half: nothing signs again */
    done = true;
    return &lic;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    uint8_t id[8];
    size_t id_len = 0;

    memset(id, 0, sizeof id);
    check(recon_psa_verify(licensing(), data, size, "SN-0001", "display", 0, id, sizeof id, &id_len) ==
          RECON_E_SIGNATURE);
    check(id_len == 0);
    for (size_t i = 0; i < sizeof id; i++) {
        check(id[i] == 0);
    }
    return 0;
}
