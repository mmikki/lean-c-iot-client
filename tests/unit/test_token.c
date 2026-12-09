/*
 * The software token on PSA (pal/freertos/token) on its own: what it
 * promises beyond what the client asks of it, which test_identity and
 * test_tls check against it as against SoftHSM. Its slots are
 * make_tokens.py's areas ($IOTC_TOKEN_AREAS).
 */
#include <stddef.h>
#include <string.h>

#include "token_private.h"
#include "unity.h"

#define PIN "1234"

/* PKCS#11 takes PINs through non-const pointers. */
static CK_UTF8CHAR pin[] = PIN;
static CK_UTF8CHAR pin_short[] = "123";
static CK_UTF8CHAR pin_long[] = "12345";
static CK_UTF8CHAR pin_new[] = "0000";

static CK_FUNCTION_LIST_PTR f;
static CK_SLOT_ID slot;
static CK_SESSION_HANDLE s;

/* The slot whose token has this label. */
static CK_SLOT_ID slot_of(const char *label)
{
    CK_SLOT_ID list[16];
    CK_ULONG n = 16;

    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_GetSlotList(CK_TRUE, list, &n));
    for (CK_ULONG i = 0; i < n; i++) {
        CK_TOKEN_INFO info;

        TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_GetTokenInfo(list[i], &info));
        if (memcmp(info.label, label, strlen(label)) == 0 && info.label[strlen(label)] == ' ') {
            return list[i];
        }
    }
    TEST_FAIL_MESSAGE(label);
    return 0;
}

void setUp(void)
{
    TEST_ASSERT_EQUAL_UINT(CKR_OK, C_GetFunctionList(&f));
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_Initialize(NULL));
    slot = slot_of("ok");
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_OpenSession(slot, CKF_SERIAL_SESSION, NULL, NULL, &s));
}

void tearDown(void)
{
    (void)f->C_Finalize(NULL);
}

static void login(void)
{
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_Login(s, CKU_USER, pin, 4));
}

/* The handles of the objects of this class. */
static CK_ULONG find(CK_OBJECT_CLASS cls, CK_OBJECT_HANDLE *out, CK_ULONG max)
{
    CK_ATTRIBUTE t = { CKA_CLASS, &cls, sizeof(cls) };
    CK_ULONG n = 0;

    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_FindObjectsInit(s, &t, 1));
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_FindObjects(s, out, max, &n));
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_FindObjectsFinal(s));
    return n;
}

static CK_OBJECT_HANDLE the_key(void)
{
    CK_OBJECT_HANDLE key = 0;

    TEST_ASSERT_EQUAL_UINT(1, find(CKO_PRIVATE_KEY, &key, 1));
    return key;
}

/* --- Nothing writable (ID-4) ------------------------------------------------- */

static void test_a_read_write_session_is_refused(void)
{
    CK_SESSION_HANDLE rw;
    CK_TOKEN_INFO info;

    TEST_ASSERT_EQUAL_UINT(CKR_TOKEN_WRITE_PROTECTED,
                           f->C_OpenSession(slot, CKF_SERIAL_SESSION | CKF_RW_SESSION, NULL, NULL, &rw));
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_GetTokenInfo(slot, &info));
    TEST_ASSERT_TRUE((info.flags & CKF_WRITE_PROTECTED) != 0U);
    TEST_ASSERT_EQUAL_UINT(0, info.ulMaxRwSessionCount);
}

static void test_what_would_change_the_token_is_not_supported(void)
{
    CK_OBJECT_HANDLE key;
    CK_OBJECT_HANDLE h = 0;
    CK_OBJECT_HANDLE pub = 0;
    CK_BBOOL no = CK_FALSE;
    CK_ATTRIBUTE a = { CKA_SENSITIVE, &no, sizeof(no) };
    CK_MECHANISM gen = { CKM_EC_KEY_PAIR_GEN, NULL, 0 };
    CK_BYTE wrapped[256];
    CK_ULONG wrapped_len = sizeof(wrapped);

    login();
    key = the_key();
    TEST_ASSERT_EQUAL_UINT(CKR_FUNCTION_NOT_SUPPORTED, f->C_CreateObject(s, &a, 1, &h));
    TEST_ASSERT_EQUAL_UINT(CKR_FUNCTION_NOT_SUPPORTED, f->C_CopyObject(s, key, &a, 1, &h));
    TEST_ASSERT_EQUAL_UINT(CKR_FUNCTION_NOT_SUPPORTED, f->C_DestroyObject(s, key));
    TEST_ASSERT_EQUAL_UINT(CKR_FUNCTION_NOT_SUPPORTED, f->C_SetAttributeValue(s, key, &a, 1));
    TEST_ASSERT_EQUAL_UINT(CKR_FUNCTION_NOT_SUPPORTED, f->C_GenerateKeyPair(s, &gen, NULL, 0, NULL, 0, &pub, &h));
    TEST_ASSERT_EQUAL_UINT(CKR_FUNCTION_NOT_SUPPORTED, f->C_WrapKey(s, &gen, key, key, wrapped, &wrapped_len));
    TEST_ASSERT_EQUAL_UINT(CKR_FUNCTION_NOT_SUPPORTED, f->C_SetPIN(s, pin, 4, pin_new, 4));
    TEST_ASSERT_EQUAL_UINT(CKR_FUNCTION_NOT_SUPPORTED, f->C_InitToken(slot, pin, 4, NULL));
}

static void test_every_function_is_there(void)
{
    /* A NULL in the list would crash a caller: PKCS#11 asks for them all.
     * The list is the version, then function pointers of one size. */
    const unsigned char *bytes = (const unsigned char *)f;
    size_t first = offsetof(CK_FUNCTION_LIST, C_Initialize);
    size_t n = (sizeof(*f) - first) / sizeof(CK_C_Initialize);

    for (size_t i = 0; i < n; i++) {
        CK_C_Initialize fn;

        memcpy((void *)&fn, bytes + first + i * sizeof(fn), sizeof(fn));
        TEST_ASSERT_NOT_NULL(fn);
    }
}

/* --- The key: it signs, and never comes out (ID-3) ----------------------------- */

static void test_the_key_is_hidden_until_the_login(void)
{
    CK_OBJECT_HANDLE h[4];

    TEST_ASSERT_EQUAL_UINT(0, find(CKO_PRIVATE_KEY, h, 4));
    TEST_ASSERT_EQUAL_UINT(2, find(CKO_CERTIFICATE, h, 4));   /* the IDevID and its CA */
    login();
    TEST_ASSERT_EQUAL_UINT(1, find(CKO_PRIVATE_KEY, h, 4));
}

static void test_the_private_key_is_never_shown(void)
{
    CK_BYTE value[64];
    CK_BBOOL sensitive = CK_FALSE;
    CK_BBOOL extractable = CK_TRUE;
    CK_ATTRIBUTE a[3] = {
        { CKA_VALUE, value, sizeof(value) },
        { CKA_SENSITIVE, &sensitive, sizeof(sensitive) },
        { CKA_EXTRACTABLE, &extractable, sizeof(extractable) },
    };

    login();
    TEST_ASSERT_EQUAL_UINT(CKR_ATTRIBUTE_SENSITIVE, f->C_GetAttributeValue(s, the_key(), a, 3));
    TEST_ASSERT_EQUAL_UINT(CK_UNAVAILABLE_INFORMATION, a[0].ulValueLen);
    TEST_ASSERT_EQUAL_UINT(CK_TRUE, sensitive);   /* the others are still read */
    TEST_ASSERT_EQUAL_UINT(CK_FALSE, extractable);
}

static void test_the_psa_key_signs_and_cannot_be_exported(void)
{
    CK_MECHANISM ecdsa = { CKM_ECDSA, NULL, 0 };
    CK_BYTE hash[32] = { 1, 2, 3 };
    CK_BYTE sig[64];
    CK_ULONG len = sizeof(sig);
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    uint8_t out[64];
    size_t out_len;
    CK_OBJECT_HANDLE key;

    login();
    key = the_key();
    TEST_ASSERT_EQUAL_UINT(0, iotc_token_key_of(slot));   /* not until it signs */
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_SignInit(s, &ecdsa, key));
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_Sign(s, hash, sizeof(hash), sig, &len));
    TEST_ASSERT_EQUAL_UINT(64, len);
    TEST_ASSERT_EQUAL_INT(PSA_SUCCESS, psa_get_key_attributes(iotc_token_key_of(slot), &attr));
    /* PSA adds SIGN_MESSAGE to SIGN_HASH itself; nothing lets it out. */
    TEST_ASSERT_EQUAL_UINT32(PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_SIGN_MESSAGE, psa_get_key_usage_flags(&attr));
    psa_reset_key_attributes(&attr);
    TEST_ASSERT_EQUAL_INT(PSA_ERROR_NOT_PERMITTED, psa_export_key(iotc_token_key_of(slot), out, sizeof(out), &out_len));
}

static void test_the_signature_size_can_be_asked_first(void)
{
    CK_MECHANISM ecdsa = { CKM_ECDSA, NULL, 0 };
    CK_BYTE hash[32] = { 0 };
    CK_BYTE sig[64];
    CK_ULONG len = 0;

    login();
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_SignInit(s, &ecdsa, the_key()));
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_Sign(s, hash, sizeof(hash), NULL, &len));
    TEST_ASSERT_EQUAL_UINT(64, len);
    len = 10;
    TEST_ASSERT_EQUAL_UINT(CKR_BUFFER_TOO_SMALL, f->C_Sign(s, hash, sizeof(hash), sig, &len));
    TEST_ASSERT_EQUAL_UINT(64, len);
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_Sign(s, hash, sizeof(hash), sig, &len));   /* still going */
    TEST_ASSERT_EQUAL_UINT(CKR_OPERATION_NOT_INITIALIZED, f->C_Sign(s, hash, sizeof(hash), sig, &len));
}

static void test_only_a_hash_is_signed(void)
{
    CK_MECHANISM ecdsa = { CKM_ECDSA, NULL, 0 };
    CK_MECHANISM other = { CKM_ECDSA_SHA256, NULL, 0 };
    CK_BYTE data[20] = { 0 };
    CK_BYTE sig[64];
    CK_ULONG len = sizeof(sig);
    CK_OBJECT_HANDLE key;

    login();
    key = the_key();
    TEST_ASSERT_EQUAL_UINT(CKR_MECHANISM_INVALID, f->C_SignInit(s, &other, key));
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_SignInit(s, &ecdsa, key));
    TEST_ASSERT_EQUAL_UINT(CKR_DATA_LEN_RANGE, f->C_Sign(s, data, sizeof(data), sig, &len));
}

static void test_signing_needs_the_login(void)
{
    CK_MECHANISM ecdsa = { CKM_ECDSA, NULL, 0 };
    CK_OBJECT_HANDLE key;

    login();
    key = the_key();
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_Logout(s));
    TEST_ASSERT_EQUAL_UINT(CKR_USER_NOT_LOGGED_IN, f->C_SignInit(s, &ecdsa, key));
}

/* --- The login ---------------------------------------------------------------- */

static void test_only_the_whole_pin_logs_in(void)
{
    TEST_ASSERT_EQUAL_UINT(CKR_PIN_INCORRECT, f->C_Login(s, CKU_USER, pin_short, 3));
    TEST_ASSERT_EQUAL_UINT(CKR_PIN_INCORRECT, f->C_Login(s, CKU_USER, pin_long, 5));
    TEST_ASSERT_EQUAL_UINT(CKR_USER_TYPE_INVALID, f->C_Login(s, CKU_SO, pin, 4));
    login();
    TEST_ASSERT_EQUAL_UINT(CKR_USER_ALREADY_LOGGED_IN, f->C_Login(s, CKU_USER, pin, 4));
}

static void test_the_login_ends_with_the_last_session(void)
{
    CK_OBJECT_HANDLE h[2];

    login();
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_CloseSession(s));
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_OpenSession(slot, CKF_SERIAL_SESSION, NULL, NULL, &s));
    TEST_ASSERT_EQUAL_UINT(0, find(CKO_PRIVATE_KEY, h, 2));
}

/* --- Its life and its areas ---------------------------------------------------------- */

static void test_it_must_be_initialized_once(void)
{
    CK_SESSION_HANDLE other;

    TEST_ASSERT_EQUAL_UINT(CKR_CRYPTOKI_ALREADY_INITIALIZED, f->C_Initialize(NULL));
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_Finalize(NULL));
    TEST_ASSERT_EQUAL_UINT(CKR_CRYPTOKI_NOT_INITIALIZED, f->C_OpenSession(slot, CKF_SERIAL_SESSION, NULL, NULL, &other));
    TEST_ASSERT_EQUAL_UINT(CKR_CRYPTOKI_NOT_INITIALIZED, f->C_Finalize(NULL));
    TEST_ASSERT_EQUAL_UINT(CKR_OK, f->C_Initialize(NULL));   /* for tearDown */
}

static void test_a_wrong_area_is_refused(void)
{
    static const uint8_t no_magic[] = "IOTS\x01\x00\x02\x00ok\x00\x00\x00\x00";
    static const uint8_t no_key[] = "IOTK\x01\x00\x02\x00ok\x00\x00\x00\x00";
    static const uint8_t unknown_tag[] = "IOTK\x01\x00\x02\x00ok\x09\x00\x01\x00x\x00\x00\x00\x00";
    static const uint8_t short_scalar[] = "IOTK\x01\x00\x02\x00ok\x03\x00\x04\x00\x01k\x01\x02\x00\x00\x00\x00";

    TEST_ASSERT_FALSE(iotc_token_add(no_magic, sizeof(no_magic)));
    TEST_ASSERT_FALSE(iotc_token_add(no_key, sizeof(no_key)));
    TEST_ASSERT_FALSE(iotc_token_add(unknown_tag, sizeof(unknown_tag)));
    TEST_ASSERT_FALSE(iotc_token_add(short_scalar, sizeof(short_scalar)));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_read_write_session_is_refused);
    RUN_TEST(test_what_would_change_the_token_is_not_supported);
    RUN_TEST(test_every_function_is_there);
    RUN_TEST(test_the_key_is_hidden_until_the_login);
    RUN_TEST(test_the_private_key_is_never_shown);
    RUN_TEST(test_the_psa_key_signs_and_cannot_be_exported);
    RUN_TEST(test_the_signature_size_can_be_asked_first);
    RUN_TEST(test_only_a_hash_is_signed);
    RUN_TEST(test_signing_needs_the_login);
    RUN_TEST(test_only_the_whole_pin_logs_in);
    RUN_TEST(test_the_login_ends_with_the_last_session);
    RUN_TEST(test_it_must_be_initialized_once);
    RUN_TEST(test_a_wrong_area_is_refused);
    return UNITY_END();
}
