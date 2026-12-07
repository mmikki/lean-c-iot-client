/*
 * Spike: config/trim with restartable ECC (R-8, EVT-4). In Mbed TLS 4.1 it
 * splits only a TLS 1.2 client's ECDHE-ECDSA handshake: the server's chain
 * and its ServerKeyExchange signature are checked through PSA's
 * interruptible verify, limited by psa_interruptible_set_max_ops()
 * (src/identity.c, --ecc-max-ops). ECDHE isn't split, and TLS 1.3 not at
 * all.
 */
#include "../trim/tf-psa-crypto-user.h"

#define MBEDTLS_ECP_RESTARTABLE
