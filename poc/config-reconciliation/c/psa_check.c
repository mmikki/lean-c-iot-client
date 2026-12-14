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
