/*
 * Mbed TLS as the build configures it (architecture, D-15; src/tls/config):
 * the version, the records' sizes, and the cipher suites the client
 * offers. The unit tests build the test configuration, which is the
 * default with a server added.
 */
#include <mbedtls/build_info.h>
#include <mbedtls/memory_buffer_alloc.h>
#include <mbedtls/ssl.h>
#include <mbedtls/ssl_ciphersuites.h>
#include <psa/crypto.h>

#include "unity.h"

static unsigned char pool[32768];

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_is_mbed_tls_4_1_2(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x04010200, MBEDTLS_VERSION_NUMBER);
}

static void test_records_are_16_kib_in_and_2_kib_out(void)
{
    TEST_ASSERT_EQUAL_INT(16384, MBEDTLS_SSL_IN_CONTENT_LEN);
    TEST_ASSERT_EQUAL_INT(2048, MBEDTLS_SSL_OUT_CONTENT_LEN);
}

static void test_offers_one_suite_for_each_tls_version(void)
{
    const int *suites = mbedtls_ssl_list_ciphersuites();

    TEST_ASSERT_EQUAL_INT(MBEDTLS_TLS1_3_AES_128_GCM_SHA256, suites[0]);
    TEST_ASSERT_EQUAL_INT(MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, suites[1]);
    TEST_ASSERT_EQUAL_INT(0, suites[2]);
}

static void test_crypto_starts_on_the_fixed_pool(void)
{
    mbedtls_memory_buffer_alloc_init(pool, sizeof(pool));
    TEST_ASSERT_EQUAL_INT(PSA_SUCCESS, psa_crypto_init());
    mbedtls_psa_crypto_free();
    mbedtls_memory_buffer_alloc_free();
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_is_mbed_tls_4_1_2);
    RUN_TEST(test_records_are_16_kib_in_and_2_kib_out);
    RUN_TEST(test_offers_one_suite_for_each_tls_version);
    RUN_TEST(test_crypto_starts_on_the_fixed_pool);
    return UNITY_END();
}
