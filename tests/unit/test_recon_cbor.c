/* The reconciled model's deterministic CBOR (its checker, reader and
 * writer) and its hooks on PSA Crypto: SHA-256 and the example licence
 * verifier, against licences this test signs with a key of its own. */
#include <psa/crypto.h>
#include <string.h>

#include "recon_cbor.h"
#include "recon_config.h"
#include "recon_psa.h"
#include "unity.h"

void setUp(void)
{
    TEST_ASSERT_EQUAL_INT(PSA_SUCCESS, psa_crypto_init());
}

void tearDown(void)
{
}

#define CHECK(ok, ...)                                                                                     \
    do {                                                                                                   \
        static const uint8_t b_[] = {__VA_ARGS__};                                                         \
        TEST_ASSERT_EQUAL_MESSAGE(ok, recon_cbor_check(b_, sizeof b_), #__VA_ARGS__);                      \
    } while (0)

/* --- The checker -------------------------------------------------------------- */

static void test_integers_only_in_their_shortest_form(void)
{
    CHECK(true, 0x00);
    CHECK(true, 0x17);
    CHECK(true, 0x20);                                         /* -1 */
    CHECK(true, 0x18, 0x18);
    CHECK(false, 0x18, 0x17);                                  /* 23 fits in the head */
    CHECK(true, 0x19, 0x01, 0x00);
    CHECK(false, 0x19, 0x00, 0xFF);
    CHECK(true, 0x1A, 0x00, 0x01, 0x00, 0x00);
    CHECK(false, 0x1A, 0x00, 0x00, 0xFF, 0xFF);
    CHECK(true, 0x1B, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00);
    CHECK(false, 0x1B, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF);
    CHECK(false, 0x1C);                                        /* reserved */
    CHECK(false, 0x1F);                                        /* indefinite */
    CHECK(false, 0x19, 0x01);                                  /* cut short */
    TEST_ASSERT_FALSE(recon_cbor_check((const uint8_t *)"", 0));
    CHECK(false, 0x01, 0x01);                                  /* something after the item */
}

static void test_text_only_in_strict_utf8(void)
{
    CHECK(true, 0x62, 0xC3, 0xA9);                             /* é */
    CHECK(true, 0x63, 0xE2, 0x82, 0xAC);                       /* € */
    CHECK(true, 0x64, 0xF0, 0x9F, 0x98, 0x80);                 /* U+1F600 */
    CHECK(true, 0x64, 0xF4, 0x8F, 0xBF, 0xBF);                 /* U+10FFFF */
    CHECK(false, 0x62, 0xC0, 0x80);                            /* overlong */
    CHECK(false, 0x63, 0xE0, 0x80, 0x80);                      /* overlong */
    CHECK(false, 0x64, 0xF0, 0x80, 0x80, 0x80);                /* overlong */
    CHECK(false, 0x63, 0xED, 0xA0, 0x80);                      /* a surrogate */
    CHECK(false, 0x64, 0xF4, 0x90, 0x80, 0x80);                /* past U+10FFFF */
    CHECK(false, 0x61, 0xF8);                                  /* no such lead byte */
    CHECK(false, 0x61, 0x80);                                  /* a continuation alone */
    CHECK(false, 0x62, 0xC3, 0x41);                            /* not a continuation */
    CHECK(false, 0x62, 0xE2, 0x82);                            /* cut short */
    CHECK(false, 0x63, 0x61, 0x62);                            /* longer than the bytes */
    CHECK(true, 0x42, 0xFF, 0x00);                             /* bytes needn't be text */
    CHECK(false, 0x42, 0xFF);
}

static void test_containers_hold_what_they_count(void)
{
    CHECK(true, 0x80);
    CHECK(true, 0xA0);
    CHECK(true, 0x82, 0x01, 0x82, 0x02, 0x03);
    CHECK(false, 0x83, 0x01, 0x02);                            /* more than there are bytes */
    CHECK(false, 0x82, 0x01);
    CHECK(false, 0xA2, 0x61, 0x61, 0x01);
    CHECK(false, 0x9F, 0x01, 0xFF);                            /* indefinite */
}

static void test_map_keys_are_scalars_in_bytewise_order_none_repeated(void)
{
    CHECK(true, 0xA2, 0x61, 0x61, 0x01, 0x61, 0x62, 0x02);
    CHECK(true, 0xA2, 0x61, 0x62, 0x01, 0x62, 0x61, 0x61, 0x02);   /* "b" before "aa": bytewise */
    CHECK(true, 0xA2, 0x01, 0x00, 0x61, 0x61, 0x00);
    CHECK(false, 0xA2, 0x61, 0x62, 0x01, 0x61, 0x61, 0x02);
    CHECK(false, 0xA2, 0x61, 0x61, 0x01, 0x61, 0x61, 0x02);
    CHECK(false, 0xA1, 0x80, 0x01);                            /* an array for a key */
    CHECK(false, 0xA1, 0xA0, 0x01);
    CHECK(true, 0xA1, 0x61, 0x61, 0xA1, 0x61, 0x62, 0x80);      /* containers as values */
}

static void test_simple_values_but_no_floats_or_tags(void)
{
    CHECK(true, 0xF4);
    CHECK(true, 0xF5);
    CHECK(true, 0xF6);
    CHECK(false, 0xF7);                                        /* undefined */
    CHECK(false, 0xF9, 0x3C, 0x00);                            /* a half float */
    CHECK(false, 0xFB, 0x3F, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00);
    CHECK(false, 0xC1, 0x01);                                  /* a tag */
}

static void test_nesting_has_a_bound(void)
{
    uint8_t d[RECON_MAX_DEPTH + 2];
    memset(d, 0x81, sizeof d);
    d[RECON_MAX_DEPTH] = 0x00;
    TEST_ASSERT_TRUE(recon_cbor_check(d, RECON_MAX_DEPTH + 1));
    d[RECON_MAX_DEPTH] = 0x81;
    d[RECON_MAX_DEPTH + 1] = 0x00;
    TEST_ASSERT_FALSE(recon_cbor_check(d, RECON_MAX_DEPTH + 2));
}

/* --- The reader --------------------------------------------------------------- */

static const uint8_t map[] = {0xA3, 0x61, 0x61, 0x18, 0x2A,          /* "a": 42 */
                              0x61, 0x62, 0x63, 0x78, 0x79, 0x7A,    /* "b": "xyz" */
                              0x61, 0x63, 0x82, 0x01, 0x02};         /* "c": [1, 2] */

static void test_get_finds_a_key_s_value_and_nothing_else(void)
{
    recon_span_t m = {map, sizeof map}, v, t, first;
    uint64_t n;
    TEST_ASSERT_TRUE(recon_cbor_check(map, sizeof map));
    TEST_ASSERT_TRUE(recon_cbor_get(m, "a", &v));
    TEST_ASSERT_TRUE(recon_cbor_uint(v, &n));
    TEST_ASSERT_EQUAL_UINT64(42, n);
    TEST_ASSERT_TRUE(recon_cbor_get(m, "b", &v));
    TEST_ASSERT_TRUE(recon_cbor_bytes(v, RECON_CBOR_TSTR, &t));
    TEST_ASSERT_EQUAL_size_t(3, t.len);
    TEST_ASSERT_EQUAL_MEMORY("xyz", t.p, 3);
    TEST_ASSERT_FALSE(recon_cbor_bytes(v, RECON_CBOR_BSTR, &t));
    TEST_ASSERT_FALSE(recon_cbor_uint(v, &n));
    TEST_ASSERT_TRUE(recon_cbor_get(m, "c", &v));
    TEST_ASSERT_TRUE(recon_cbor_array(v, &n, &first));
    TEST_ASSERT_EQUAL_UINT64(2, n);
    TEST_ASSERT_TRUE(recon_cbor_next(&first));
    TEST_ASSERT_TRUE(recon_cbor_uint(first, &n));
    TEST_ASSERT_EQUAL_UINT64(2, n);
    TEST_ASSERT_FALSE(recon_cbor_map(v, &n, &first));
    TEST_ASSERT_FALSE(recon_cbor_get(m, "d", &v));
    TEST_ASSERT_FALSE(recon_cbor_get(m, "", &v));
    TEST_ASSERT_TRUE(recon_cbor_map(m, &n, &first));
    TEST_ASSERT_EQUAL_UINT64(3, n);
    TEST_ASSERT_FALSE(recon_cbor_array(m, &n, &first));
    TEST_ASSERT_FALSE(recon_cbor_get(v, "a", &t));             /* an array isn't a map */
}

static void test_the_reader_stops_at_what_isn_t_there(void)
{
    static const uint8_t key_only[] = {0xA1, 0x61, 0x61};      /* a value missing, after another key */
    static const uint8_t bad_key[] = {0xA1, 0x61, 0xFF, 0x01}; /* a key that isn't text */
    static const uint8_t long_text[] = {0x63, 0x61};
    static const uint8_t not_shortest[] = {0x18, 0x05};
    recon_span_t v, t = {NULL, 0};
    uint64_t n;
    TEST_ASSERT_FALSE(recon_cbor_get((recon_span_t){key_only, sizeof key_only}, "b", &v));
    TEST_ASSERT_FALSE(recon_cbor_get((recon_span_t){bad_key, sizeof bad_key}, "a", &v));
    TEST_ASSERT_FALSE(recon_cbor_bytes((recon_span_t){long_text, sizeof long_text}, RECON_CBOR_TSTR, &v));
    TEST_ASSERT_FALSE(recon_cbor_uint((recon_span_t){not_shortest, sizeof not_shortest}, &n));
    TEST_ASSERT_FALSE(recon_cbor_next(&t));
    TEST_ASSERT_FALSE(recon_cbor_array(t, &n, &v));
    TEST_ASSERT_FALSE(recon_cbor_map(t, &n, &v));
}

/* --- The writer --------------------------------------------------------------- */

static void test_the_writer_writes_each_head_in_its_shortest_form(void)
{
    static const struct {
        uint64_t n;
        size_t len;
        uint8_t first;
    } cases[] = {{0, 1, 0x00},          {23, 1, 0x17},          {24, 2, 0x18},
                 {255, 2, 0x18},        {256, 3, 0x19},         {65535, 3, 0x19},
                 {65536, 5, 0x1A},      {0xFFFFFFFFu, 5, 0x1A}, {0x100000000u, 9, 0x1B},
                 {UINT64_MAX, 9, 0x1B}};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        uint8_t buf[9];
        recon_writer_t w;
        uint64_t back;
        recon_w_init(&w, buf, sizeof buf);
        recon_w_uint(&w, cases[i].n);
        TEST_ASSERT_TRUE(w.ok);
        TEST_ASSERT_EQUAL_size_t(cases[i].len, w.len);
        TEST_ASSERT_EQUAL_HEX8(cases[i].first, buf[0]);
        TEST_ASSERT_TRUE(recon_cbor_check(buf, w.len));
        TEST_ASSERT_TRUE(recon_cbor_uint((recon_span_t){buf, w.len}, &back));
        TEST_ASSERT_EQUAL_UINT64(cases[i].n, back);
    }
}

static void test_the_writer_measures_without_a_buffer_and_stops_at_its_end(void)
{
    static const uint8_t want[] = {0xA2, 0x61, 0x61, 0xF5, 0x61, 0x62, 0x42, 0x01, 0x02};
    static const uint8_t two[] = {1, 2};
    uint8_t buf[sizeof want];
    recon_writer_t w;

    recon_w_init(&w, NULL, 0);
    recon_w_head(&w, 5, 2);
    recon_w_text(&w, "a");
    recon_w_bool(&w, true);
    recon_w_text(&w, "b");
    recon_w_bytes(&w, RECON_CBOR_BSTR, two, 2);
    TEST_ASSERT_TRUE(w.ok);
    TEST_ASSERT_EQUAL_size_t(sizeof want, w.len);

    recon_w_init(&w, buf, sizeof buf);
    recon_w_head(&w, 5, 2);
    recon_w_text(&w, "a");
    recon_w_bool(&w, true);
    recon_w_text(&w, "b");
    recon_w_bytes(&w, RECON_CBOR_BSTR, two, 2);
    TEST_ASSERT_TRUE(w.ok);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, buf, sizeof want);

    recon_w_init(&w, buf, 3);
    recon_w_text(&w, "abc");                                   /* 4 bytes: the head fits, the text not */
    TEST_ASSERT_FALSE(w.ok);
    TEST_ASSERT_EQUAL_size_t(1, w.len);
    recon_w_bool(&w, false);                                   /* what still fits doesn't make it ok */
    TEST_ASSERT_FALSE(w.ok);
}

/* --- PSA: the hash ------------------------------------------------------------ */

static void test_the_hash_is_sha256_cut_short(void)
{
    static const uint8_t abc_sha256[RECON_HASH_BYTES] = {0xBA, 0x78, 0x16, 0xBF, 0x8F, 0x01, 0xCF, 0xEA,
                                                         0x41, 0x41, 0x40, 0xDE, 0x5D, 0xAE, 0x22, 0x23};
    uint8_t out[RECON_HASH_BYTES + 1];
    memset(out, 0xEE, sizeof out);
    recon_psa_hash(NULL, (const uint8_t *)"abc", 3, out);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(abc_sha256, out, RECON_HASH_BYTES);
    TEST_ASSERT_EQUAL_HEX8(0xEE, out[RECON_HASH_BYTES]);
}

/* --- PSA: the example licence verifier ---------------------------------------- */

#define SERIAL "dev-0001"
#define NOT_AFTER 2000000000u

static psa_key_id_t signer;
static recon_psa_licensing_t lic;

/* A licence's body, with each field as given; NULL leaves it out. */
typedef struct {
    const char *id, *device;
    const char *const *domains;
    size_t n_domains;
    bool domains_not_array, not_after_text, omit_not_after;
} body_t;

static const char *const display_only[] = {"display"};
static const char *const two_domains[] = {"fwd", "display"};

static body_t good(void)
{
    return (body_t){"L-17", SERIAL, display_only, 1, false, false, false};
}

static size_t write_body(const body_t *b, uint8_t *buf, size_t cap)
{
    recon_writer_t w;
    recon_w_init(&w, buf, cap);
    recon_w_head(&w, 5, 1U + (b->id != NULL ? 1U : 0U) + (b->device != NULL ? 1U : 0U) + (b->omit_not_after ? 0U : 1U));
    if (b->id != NULL) {
        recon_w_text(&w, "id");
        recon_w_text(&w, b->id);
    }
    if (b->device != NULL) {
        recon_w_text(&w, "device");
        recon_w_text(&w, b->device);
    }
    recon_w_text(&w, "domains");
    if (b->domains_not_array) {
        recon_w_text(&w, "display");
    } else {
        recon_w_head(&w, 4, b->n_domains);
        for (size_t i = 0; i < b->n_domains; i++) {
            recon_w_text(&w, b->domains[i]);
        }
    }
    if (!b->omit_not_after) {
        recon_w_text(&w, "not_after");
        if (b->not_after_text) {
            recon_w_text(&w, "never");
        } else {
            recon_w_uint(&w, NOT_AFTER);
        }
    }
    TEST_ASSERT_TRUE(w.ok);
    return w.len;
}

/* The licence {"sig": .., "body": ..} around a body's bytes, signed;
 * flip spoils the signature. */
static size_t seal(const uint8_t *body, size_t body_len, bool flip, uint8_t *buf, size_t cap)
{
    uint8_t sig[PSA_SIGNATURE_MAX_SIZE];
    size_t sig_len = 0;
    TEST_ASSERT_EQUAL_INT(PSA_SUCCESS, psa_sign_message(signer, PSA_ALG_ECDSA(PSA_ALG_SHA_256), body, body_len,
                                                        sig, sizeof sig, &sig_len));
    TEST_ASSERT_EQUAL_size_t(64, sig_len);
    sig[0] ^= flip ? 1 : 0;
    recon_writer_t w;
    recon_w_init(&w, buf, cap);
    recon_w_head(&w, 5, 2);
    recon_w_text(&w, "sig");                                   /* "sig" sorts before "body": 0x63 < 0x64 */
    recon_w_bytes(&w, RECON_CBOR_BSTR, sig, sig_len);
    recon_w_text(&w, "body");
    recon_w_bytes(&w, RECON_CBOR_BSTR, body, body_len);
    TEST_ASSERT_TRUE(w.ok);
    return w.len;
}

static uint8_t licence[256];
static uint8_t id[8];
static size_t id_len;

static recon_result_t verify_as(const body_t *b, bool flip, const char *domain, uint64_t now, size_t cap)
{
    uint8_t body[160];
    size_t body_len = write_body(b, body, sizeof body);
    size_t n = seal(body, body_len, flip, licence, sizeof licence);
    id_len = 0;
    memset(id, 0, sizeof id);
    return recon_psa_verify(&lic, licence, n, SERIAL, domain, now, id, cap, &id_len);
}

static void licensing_key(void)
{
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    uint8_t point[PSA_EXPORT_PUBLIC_KEY_MAX_SIZE];
    size_t len = 0;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    TEST_ASSERT_EQUAL_INT(PSA_SUCCESS, psa_generate_key(&a, &signer));
    TEST_ASSERT_EQUAL_INT(PSA_SUCCESS, psa_export_public_key(signer, point, sizeof point, &len));
    TEST_ASSERT_EQUAL_size_t(65, len);
    TEST_ASSERT_EQUAL_INT(PSA_SUCCESS, recon_psa_licensing(&lic, point, len));
}

static void forget_key(void)
{
    psa_destroy_key(signer);
    psa_destroy_key(lic.key);
}

static void test_a_licence_signed_for_the_device_and_domain_gives_its_id(void)
{
    licensing_key();
    body_t b = good();
    TEST_ASSERT_EQUAL_INT(RECON_OK, verify_as(&b, false, "display", NOT_AFTER - 1, sizeof id));
    TEST_ASSERT_EQUAL_size_t(4, id_len);
    TEST_ASSERT_EQUAL_MEMORY("L-17", id, 4);
    TEST_ASSERT_EQUAL_INT(RECON_OK, verify_as(&b, false, "display", NOT_AFTER, sizeof id));   /* its last second */
    b.domains = two_domains;
    b.n_domains = 2;
    TEST_ASSERT_EQUAL_INT(RECON_OK, verify_as(&b, false, "display", 0, sizeof id));
    TEST_ASSERT_EQUAL_INT(RECON_OK, verify_as(&b, false, "fwd", 0, sizeof id));
    /* An id longer than the room: as much as fits, and its length, which
     * the device refuses (RECON_E_LICENCE_ID). */
    b.id = "L-0123456789";
    TEST_ASSERT_EQUAL_INT(RECON_OK, verify_as(&b, false, "fwd", 0, 4));
    TEST_ASSERT_EQUAL_size_t(12, id_len);
    TEST_ASSERT_EQUAL_MEMORY("L-01", id, 4);
    TEST_ASSERT_EQUAL_HEX8(0, id[4]);
    forget_key();
}

static void test_a_licence_is_refused_for_each_reason(void)
{
    licensing_key();
    body_t b = good();
    TEST_ASSERT_EQUAL_INT(RECON_E_SIGNATURE, verify_as(&b, true, "display", 0, sizeof id));
    b.device = "dev-0002";
    TEST_ASSERT_EQUAL_INT(RECON_E_DEVICE, verify_as(&b, false, "display", 0, sizeof id));
    b.device = "dev-000";
    TEST_ASSERT_EQUAL_INT(RECON_E_DEVICE, verify_as(&b, false, "display", 0, sizeof id));
    b = good();
    TEST_ASSERT_EQUAL_INT(RECON_E_DOMAIN, verify_as(&b, false, "fwd", 0, sizeof id));
    b.n_domains = 0;
    TEST_ASSERT_EQUAL_INT(RECON_E_DOMAIN, verify_as(&b, false, "display", 0, sizeof id));
    b = good();
    TEST_ASSERT_EQUAL_INT(RECON_E_EXPIRED, verify_as(&b, false, "display", NOT_AFTER + 1ull, sizeof id));
    TEST_ASSERT_EQUAL_size_t(0, id_len);
    forget_key();
}

/* Signed but not of the form: the licensing server's mistake, refused as
 * not its licence. */
static void test_a_signed_body_missing_a_field_is_refused_as_unsigned(void)
{
    licensing_key();
    body_t b = good();
    b.id = NULL;
    TEST_ASSERT_EQUAL_INT(RECON_E_SIGNATURE, verify_as(&b, false, "display", 0, sizeof id));
    b = good();
    b.device = NULL;
    TEST_ASSERT_EQUAL_INT(RECON_E_SIGNATURE, verify_as(&b, false, "display", 0, sizeof id));
    b = good();
    b.domains_not_array = true;
    TEST_ASSERT_EQUAL_INT(RECON_E_SIGNATURE, verify_as(&b, false, "display", 0, sizeof id));
    b = good();
    b.omit_not_after = true;
    TEST_ASSERT_EQUAL_INT(RECON_E_SIGNATURE, verify_as(&b, false, "display", 0, sizeof id));
    b = good();
    b.not_after_text = true;
    TEST_ASSERT_EQUAL_INT(RECON_E_SIGNATURE, verify_as(&b, false, "display", 0, sizeof id));

    static const uint8_t not_cbor[] = {0xA1, 0x61};
    size_t n = seal(not_cbor, sizeof not_cbor, false, licence, sizeof licence);
    TEST_ASSERT_EQUAL_INT(RECON_E_SIGNATURE, recon_psa_verify(&lic, licence, n, SERIAL, "display", 0, id,
                                                               sizeof id, &id_len));
    forget_key();
}

static void test_what_isn_t_a_licence_is_refused_before_any_signature_is_checked(void)
{
    static const uint8_t not_cbor[] = {0xA1, 0x63, 0x73, 0x69};
    static const uint8_t no_sig[] = {0xA1, 0x64, 'b', 'o', 'd', 'y', 0x40};
    static const uint8_t no_body[] = {0xA1, 0x63, 's', 'i', 'g', 0x40};
    static const uint8_t text_body[] = {0xA2, 0x63, 's', 'i', 'g', 0x40, 0x64, 'b', 'o', 'd', 'y', 0x60};
    static const uint8_t text_sig[] = {0xA2, 0x63, 's', 'i', 'g', 0x60, 0x64, 'b', 'o', 'd', 'y', 0x40};
    static const struct {
        const uint8_t *p;
        size_t len;
    } cases[] = {{not_cbor, sizeof not_cbor},
                 {no_sig, sizeof no_sig},
                 {no_body, sizeof no_body},
                 {text_body, sizeof text_body},
                 {text_sig, sizeof text_sig}};
    licensing_key();
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        TEST_ASSERT_EQUAL_INT(RECON_E_SIGNATURE, recon_psa_verify(&lic, cases[i].p, cases[i].len, SERIAL,
                                                                   "display", 0, id, sizeof id, &id_len));
    }
    forget_key();
}

static void test_a_licensing_key_must_be_a_p256_point(void)
{
    uint8_t point[65] = {0x04};   /* (0, 0): not on the curve */
    recon_psa_licensing_t bad;
    TEST_ASSERT_NOT_EQUAL_INT(PSA_SUCCESS, recon_psa_licensing(&bad, point, sizeof point));
    TEST_ASSERT_NOT_EQUAL_INT(PSA_SUCCESS, recon_psa_licensing(&bad, point, 33));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_integers_only_in_their_shortest_form);
    RUN_TEST(test_text_only_in_strict_utf8);
    RUN_TEST(test_containers_hold_what_they_count);
    RUN_TEST(test_map_keys_are_scalars_in_bytewise_order_none_repeated);
    RUN_TEST(test_simple_values_but_no_floats_or_tags);
    RUN_TEST(test_nesting_has_a_bound);
    RUN_TEST(test_get_finds_a_key_s_value_and_nothing_else);
    RUN_TEST(test_the_reader_stops_at_what_isn_t_there);
    RUN_TEST(test_the_writer_writes_each_head_in_its_shortest_form);
    RUN_TEST(test_the_writer_measures_without_a_buffer_and_stops_at_its_end);
    RUN_TEST(test_the_hash_is_sha256_cut_short);
    RUN_TEST(test_a_licence_signed_for_the_device_and_domain_gives_its_id);
    RUN_TEST(test_a_licence_is_refused_for_each_reason);
    RUN_TEST(test_a_signed_body_missing_a_field_is_refused_as_unsigned);
    RUN_TEST(test_what_isn_t_a_licence_is_refused_before_any_signature_is_checked);
    RUN_TEST(test_a_licensing_key_must_be_a_p256_point);
    return UNITY_END();
}
