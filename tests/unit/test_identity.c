/*
 * The identity on PKCS#11 (ID-1 to ID-12; architecture, section 6.3), on
 * SoftHSM2 tokens that tests/identity/make_tokens.py leaves as a factory
 * would, each with one thing wrong but "ok". iotc_init() opens it.
 */
#include <stdlib.h>
#include <string.h>

#include "fixture.h"

#define PIN "1234"

static const char *module(void)
{
    const char *m = getenv("IOTC_TEST_PKCS11");

    TEST_ASSERT_NOT_NULL_MESSAGE(m, "IOTC_TEST_PKCS11: the token library, which ctest sets");
    return m;
}

/* iotc_init() on this token, with the factory's key label and the PIN. */
static iotc_status_t open_token(const char *token)
{
    cfg.identity.module_path = module();
    cfg.identity.token_label = token;
    cfg.identity.key_label = "idevid";
    cfg.identity.pin = PIN;
    return iotc_init(&client, &cfg, &pal);
}

static uint32_t log_u32(const char *event, const char *key)
{
    const iotc_log_field_t *f = fake_pal_log_field(&pal, fake_pal_find_log(&pal, event), key);

    TEST_ASSERT_NOT_NULL_MESSAGE(f, key);
    return f != NULL ? f->v.u32 : 0U;   /* for cppcheck: Unity's assert returns */
}

/* iotc_init() refused it, and the log says why. */
static void assert_refused(const char *check)
{
    int i = fake_pal_find_log(&pal, "identity.failed");

    TEST_ASSERT_TRUE_MESSAGE(i >= 0, "no identity.failed");
    TEST_ASSERT_EQUAL_STRING(check, fake_pal_log_str(&pal, i, "check"));
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log(&pal, "identity.opened"));
}

/* --- As a factory leaves it ------------------------------------------------- */

static void test_opens_the_idevid_and_its_ca(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, open_token("ok"));
    TEST_ASSERT_EQUAL_UINT32(256, log_u32("identity.opened", "key_bits"));
    TEST_ASSERT_EQUAL_UINT32(2, log_u32("identity.opened", "certs"));
    TEST_ASSERT_EQUAL_UINT32(2048, log_u32("identity.opened", "limit"));
    TEST_ASSERT_TRUE(log_u32("identity.opened", "bytes") < 2048U);
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log(&pal, "identity.failed"));
}

static void test_the_serial_number_is_the_idevids(void)
{
    cfg.client_id = NULL;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, open_token("ok"));
    TEST_ASSERT_EQUAL_STRING("SX100-000300", iotc_serial(&client));
    TEST_ASSERT_EQUAL_MEMORY("SX100-000300", client.connect_info.pClientIdentifier, 12);
    TEST_ASSERT_EQUAL_UINT16(12, client.connect_info.clientIdentifierLength);
}

static void test_a_client_id_of_its_own_keeps_the_serial_number(void)
{
    cfg.client_id = "another-id";
    TEST_ASSERT_EQUAL_INT(IOTC_OK, open_token("ok"));
    TEST_ASSERT_EQUAL_STRING("SX100-000300", iotc_serial(&client));
    TEST_ASSERT_EQUAL_MEMORY("another-id", client.connect_info.pClientIdentifier, 10);
}

static void test_every_ca_certificate_stored_with_it_is_read(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, open_token("two-cas"));
    TEST_ASSERT_EQUAL_UINT32(3, log_u32("identity.opened", "certs"));
}

static void test_an_idevid_without_a_ca_opens(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, open_token("no-ca"));
    TEST_ASSERT_EQUAL_UINT32(1, log_u32("identity.opened", "certs"));
}

static void test_opening_again_and_again_holds_no_more_memory(void)
{
    /* Each open closes the one before (src/core/identity.h); a leak would
     * use up Mbed TLS's fixed pool. */
    for (int i = 0; i < 200; i++) {
        pal.n_log = 0;
        TEST_ASSERT_EQUAL_INT(IOTC_OK, open_token(i % 2 == 0 ? "ok" : "two-cas"));
    }
}

/* --- The token ---------------------------------------------------------------- */

static void test_no_token_library_is_refused(void)
{
    cfg.identity.module_path = "/nonexistent/libtoken.so";
    cfg.identity.token_label = "ok";
    cfg.identity.key_label = "idevid";
    TEST_ASSERT_EQUAL_INT(IOTC_E_IDENTITY, iotc_init(&client, &cfg, &pal));
    assert_refused("token_library");
}

static void test_an_unknown_token_is_refused(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_E_IDENTITY, open_token("not-there"));
    assert_refused("token");
}

static void test_a_wrong_or_missing_pin_is_refused(void)
{
    cfg.identity.pin = "9999";
    cfg.identity.module_path = module();
    cfg.identity.token_label = "ok";
    cfg.identity.key_label = "idevid";
    TEST_ASSERT_EQUAL_INT(IOTC_E_IDENTITY, iotc_init(&client, &cfg, &pal));
    assert_refused("login");
    TEST_ASSERT_EQUAL_UINT32(0xA0, log_u32("identity.failed", "error"));   /* CKR_PIN_INCORRECT */

    pal.n_log = 0;
    cfg.identity.pin = NULL;
    TEST_ASSERT_EQUAL_INT(IOTC_E_IDENTITY, iotc_init(&client, &cfg, &pal));
    assert_refused("login");
}

static void test_an_unknown_key_is_refused(void)
{
    cfg.identity.module_path = module();
    cfg.identity.token_label = "ok";
    cfg.identity.key_label = "ldevid";
    cfg.identity.pin = PIN;
    TEST_ASSERT_EQUAL_INT(IOTC_E_IDENTITY, iotc_init(&client, &cfg, &pal));
    assert_refused("key");
}

/* --- The IDevID ---------------------------------------------------------------- */

static void test_a_key_this_build_cant_use_is_refused(void)
{
    /* P-384: ID-5's "should", not in the default configuration (D-15). */
    TEST_ASSERT_EQUAL_INT(IOTC_E_IDENTITY, open_token("p384"));
    assert_refused("key_type");
}

static void test_an_idevid_for_another_key_is_refused(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_E_IDENTITY, open_token("mismatch"));
    assert_refused("key_mismatch");
}

static void test_an_idevid_without_a_serial_number_is_refused(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_E_IDENTITY, open_token("no-serial"));
    assert_refused("serial");
}

static void test_a_serial_number_that_isnt_a_topic_level_is_refused(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_E_IDENTITY, open_token("bad-serial"));   /* "SX100/300" */
    assert_refused("serial");
}

static void test_an_idevid_with_two_serial_numbers_is_refused(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_E_IDENTITY, open_token("two-serials"));   /* which names the topics? */
    assert_refused("serial");
}

static void test_a_serial_number_longer_than_the_profiles_client_id_is_refused(void)
{
    static iotc_profile_t short_ids;

    short_ids = *iotc_profile_generic();
    short_ids.client_id_max = 8;
    cfg.profile = &short_ids;
    cfg.client_id = NULL;
    TEST_ASSERT_EQUAL_INT(IOTC_E_IDENTITY, open_token("ok"));
    assert_refused("client_id");
}

/* --- ID-12: the Certificate message and the send buffer ------------------------- */

static void test_certificates_that_just_fit_the_send_buffer_open(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, open_token("fits"));
    TEST_ASSERT_EQUAL_UINT32(2048, log_u32("identity.opened", "bytes"));
}

static void test_certificates_a_byte_too_large_are_refused_by_name(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_E_IDENTITY, open_token("too-large"));
    assert_refused("too_large");
    TEST_ASSERT_EQUAL_UINT32(2049, log_u32("identity.failed", "bytes"));
    TEST_ASSERT_EQUAL_UINT32(2048, log_u32("identity.failed", "limit"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_opens_the_idevid_and_its_ca);
    RUN_TEST(test_the_serial_number_is_the_idevids);
    RUN_TEST(test_a_client_id_of_its_own_keeps_the_serial_number);
    RUN_TEST(test_every_ca_certificate_stored_with_it_is_read);
    RUN_TEST(test_an_idevid_without_a_ca_opens);
    RUN_TEST(test_opening_again_and_again_holds_no_more_memory);
    RUN_TEST(test_no_token_library_is_refused);
    RUN_TEST(test_an_unknown_token_is_refused);
    RUN_TEST(test_a_wrong_or_missing_pin_is_refused);
    RUN_TEST(test_an_unknown_key_is_refused);
    RUN_TEST(test_a_key_this_build_cant_use_is_refused);
    RUN_TEST(test_an_idevid_for_another_key_is_refused);
    RUN_TEST(test_an_idevid_without_a_serial_number_is_refused);
    RUN_TEST(test_a_serial_number_that_isnt_a_topic_level_is_refused);
    RUN_TEST(test_an_idevid_with_two_serial_numbers_is_refused);
    RUN_TEST(test_a_serial_number_longer_than_the_profiles_client_id_is_refused);
    RUN_TEST(test_certificates_that_just_fit_the_send_buffer_open);
    RUN_TEST(test_certificates_a_byte_too_large_are_refused_by_name);
    return UNITY_END();
}
