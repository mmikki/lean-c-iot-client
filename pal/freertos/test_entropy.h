/*
 * TEST ONLY: the seed for test_entropy.c's stand-in for a TRNG, from the
 * test's settings. Not for a product (SEC-2).
 */
#ifndef IOTC_TEST_ENTROPY_H
#define IOTC_TEST_ENTROPY_H

#include <stddef.h>
#include <stdint.h>

/* At least 32 bytes, or iotc_pal_freertos_entropy() fails. */
void iotc_test_entropy_seed(const uint8_t *seed, size_t len);

#endif /* IOTC_TEST_ENTROPY_H */
