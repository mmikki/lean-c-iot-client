/* A copy of poc/pkcs11-signing/src/psa_token.c (PoC-1), unchanged: the
 * spike's container sees only poc/spike/. */
/*
 * PoC-1, R-9: a minimal PKCS#11 token that signs with Mbed TLS's own PSA API.
 *
 * It stands in for a software token on the same Mbed TLS, as corePKCS11
 * would be on FreeRTOS. Linked into the client, a TLS signature then goes:
 *
 *   psa_sign_hash(IDevID)          outer call, in the PSA core
 *     -> iotc_p11 opaque driver
 *       -> C_Sign (this file)
 *         -> psa_sign_hash(volatile key)    inner call: re-enters the core
 *
 * That re-entry is what R-9 asks about.
 *
 * Only what src/p11.c uses is implemented. The objects come from files in
 * $PSA_TOKEN_DIR, written by the tests:
 *   key.raw        the private scalar (32 bytes: P-256, 48 bytes: P-384)
 *   idevid.der     the IDevID certificate
 *   idevid-ca.der  the issuing CA's certificate (optional)
 *
 * PSA_TOKEN_MODE=lazy imports the key inside every C_Sign and destroys it
 * afterwards, so slots are allocated and freed during the outer operation,
 * as corePKCS11 with Mbed TLS 3.6's PSA-backed pk_sign() does. The default,
 * "eager", imports it once in C_Initialize.
 *
 * On FreeRTOS there are no files: the firmware calls psa_token_set_objects()
 * before C_Initialize, with the objects from its configuration blob.
 *
 * This is test code: the private key is a plain file or plain memory.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <p11-kit/pkcs11.h>
#include <psa/crypto.h>

#include "iotc_p11_driver.h"
#include "log.h"

#define TOKEN_LABEL "psa-token"
#define MAX_FILE 2048

enum { H_PRIV = 1, H_PUB, H_CERT, H_CA, H_COUNT };

static struct {
    int initialized, lazy;
    uint8_t scalar[48];
    size_t scalar_len;
    psa_key_id_t key;               /* eager mode only */
    uint8_t point[2 + 97];          /* DER OCTET STRING around 04 || X || Y */
    size_t point_len;
    uint8_t cert[MAX_FILE], ca[MAX_FILE];
    size_t cert_len, ca_len;
    /* C_FindObjects state */
    CK_OBJECT_HANDLE found;
    int find_active;
} t;

int psa_token_set_objects(const uint8_t *scalar, size_t scalar_len, const uint8_t *cert,
                          size_t cert_len, const uint8_t *ca, size_t ca_len, int lazy);

static int objects_set;

/* Objects from memory instead of $PSA_TOKEN_DIR. Call before C_Initialize. */
int psa_token_set_objects(const uint8_t *scalar, size_t scalar_len, const uint8_t *cert,
                          size_t cert_len, const uint8_t *ca, size_t ca_len, int lazy)
{
    if (scalar_len > sizeof(t.scalar) || cert_len > sizeof(t.cert) || ca_len > sizeof(t.ca)) {
        return -1;
    }
    memcpy(t.scalar, scalar, scalar_len);
    t.scalar_len = scalar_len;
    memcpy(t.cert, cert, cert_len);
    t.cert_len = cert_len;
    memcpy(t.ca, ca, ca_len);
    t.ca_len = ca_len;
    t.lazy = lazy;
    objects_set = 1;
    return 0;
}

#if !defined(PSA_TOKEN_NO_FILES)
static size_t read_file(const char *dir, const char *name, uint8_t *buf, size_t size)
{
    char path[512];
    FILE *fp;
    size_t n;

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    fp = fopen(path, "rb");
    if (fp == NULL) {
        return 0;
    }
    n = fread(buf, 1, size, fp);
    fclose(fp);
    return n;
}
#endif

static psa_status_t import_key(psa_key_id_t *key)
{
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_status_t st;

    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, t.scalar_len * 8);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_EXPORT);
    psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));
    st = psa_import_key(&a, t.scalar, t.scalar_len, key);
    psa_reset_key_attributes(&a);
    return st;
}

static CK_RV tok_Initialize(CK_VOID_PTR args)
{
    psa_key_id_t key;
    size_t len;

    (void) args;
    if (t.initialized) {
        return CKR_CRYPTOKI_ALREADY_INITIALIZED;
    }
    if (psa_crypto_init() != PSA_SUCCESS) {
        return CKR_GENERAL_ERROR;
    }
#if !defined(PSA_TOKEN_NO_FILES)
    if (!objects_set) {
        const char *dir = getenv("PSA_TOKEN_DIR");
        const char *mode = getenv("PSA_TOKEN_MODE");
        if (dir == NULL) {
            return CKR_GENERAL_ERROR;
        }
        t.lazy = mode != NULL && strcmp(mode, "lazy") == 0;
        t.scalar_len = read_file(dir, "key.raw", t.scalar, sizeof(t.scalar));
        t.cert_len = read_file(dir, "idevid.der", t.cert, sizeof(t.cert));
        t.ca_len = read_file(dir, "idevid-ca.der", t.ca, sizeof(t.ca));
    }
#endif
    if ((t.scalar_len != 32 && t.scalar_len != 48) || t.cert_len == 0) {
        return CKR_GENERAL_ERROR;
    }

    /* The public key, wrapped as CKA_EC_POINT is: 04 len 04 || X || Y. */
    if (import_key(&key) != PSA_SUCCESS
        || psa_export_public_key(key, t.point + 2, sizeof(t.point) - 2, &len) != PSA_SUCCESS) {
        return CKR_GENERAL_ERROR;
    }
    t.point[0] = 0x04;
    t.point[1] = (uint8_t) len;
    t.point_len = len + 2;
    if (t.lazy) {
        psa_destroy_key(key);
    } else {
        t.key = key;
    }
    t.initialized = 1;
    return CKR_OK;
}

static CK_RV tok_Finalize(CK_VOID_PTR reserved)
{
    (void) reserved;
    if (t.key != 0) {
        psa_destroy_key(t.key);
    }
    memset(&t, 0, sizeof(t));
    objects_set = 0;
    return CKR_OK;
}

static CK_RV tok_GetSlotList(CK_BBOOL present, CK_SLOT_ID_PTR list, CK_ULONG_PTR count)
{
    (void) present;
    if (list != NULL && *count >= 1) {
        list[0] = 1;
    }
    *count = 1;
    return CKR_OK;
}

static CK_RV tok_GetTokenInfo(CK_SLOT_ID slot, CK_TOKEN_INFO_PTR info)
{
    (void) slot;
    memset(info, 0, sizeof(*info));
    memset(info->label, ' ', sizeof(info->label));
    memcpy(info->label, TOKEN_LABEL, strlen(TOKEN_LABEL));
    info->flags = CKF_TOKEN_INITIALIZED;   /* no login needed */
    return CKR_OK;
}

static CK_RV tok_OpenSession(CK_SLOT_ID slot, CK_FLAGS flags, CK_VOID_PTR app,
                           CK_NOTIFY notify, CK_SESSION_HANDLE_PTR session)
{
    (void) slot; (void) flags; (void) app; (void) notify;
    *session = 1;
    return CKR_OK;
}

static CK_RV tok_CloseSession(CK_SESSION_HANDLE s) { (void) s; return CKR_OK; }

static CK_RV tok_Login(CK_SESSION_HANDLE s, CK_USER_TYPE u, CK_UTF8CHAR_PTR pin, CK_ULONG len)
{
    (void) s; (void) u; (void) pin; (void) len;
    return CKR_OK;
}

static int label_is(const CK_ATTRIBUTE *a, const char *label)
{
    return a->ulValueLen == strlen(label) && memcmp(a->pValue, label, a->ulValueLen) == 0;
}

static CK_RV tok_FindObjectsInit(CK_SESSION_HANDLE s, CK_ATTRIBUTE_PTR tmpl, CK_ULONG n)
{
    CK_OBJECT_CLASS cls = (CK_OBJECT_CLASS) -1;
    const CK_ATTRIBUTE *label = NULL;

    (void) s;
    for (CK_ULONG i = 0; i < n; i++) {
        if (tmpl[i].type == CKA_CLASS) cls = *(CK_OBJECT_CLASS *) tmpl[i].pValue;
        if (tmpl[i].type == CKA_LABEL) label = &tmpl[i];
    }
    t.found = CK_INVALID_HANDLE;
    if (label != NULL && label_is(label, "idevid")) {
        if (cls == CKO_PRIVATE_KEY) t.found = H_PRIV;
        if (cls == CKO_PUBLIC_KEY) t.found = H_PUB;
        if (cls == CKO_CERTIFICATE) t.found = H_CERT;
    } else if (label != NULL && label_is(label, "idevid-ca") && cls == CKO_CERTIFICATE && t.ca_len) {
        t.found = H_CA;
    }
    t.find_active = 1;
    return CKR_OK;
}

static CK_RV tok_FindObjects(CK_SESSION_HANDLE s, CK_OBJECT_HANDLE_PTR out, CK_ULONG max, CK_ULONG_PTR n)
{
    (void) s;
    *n = 0;
    if (t.find_active && t.found != CK_INVALID_HANDLE && max >= 1) {
        out[0] = t.found;
        *n = 1;
        t.found = CK_INVALID_HANDLE;
    }
    return CKR_OK;
}

static CK_RV tok_FindObjectsFinal(CK_SESSION_HANDLE s) { (void) s; t.find_active = 0; return CKR_OK; }

static CK_RV tok_GetAttributeValue(CK_SESSION_HANDLE s, CK_OBJECT_HANDLE h, CK_ATTRIBUTE_PTR a, CK_ULONG n)
{
    const uint8_t *value = NULL;
    size_t len = 0;

    (void) s;
    if (n != 1) {
        return CKR_ARGUMENTS_BAD;
    }
    if (a->type == CKA_CLASS && h >= H_PRIV && h <= H_CA) {
        static const CK_OBJECT_CLASS classes[] = { CKO_PRIVATE_KEY, CKO_PUBLIC_KEY,
                                                   CKO_CERTIFICATE, CKO_CERTIFICATE };
        value = (const uint8_t *) &classes[h - H_PRIV];
        len = sizeof(CK_OBJECT_CLASS);
    } else if ((h == H_CERT || h == H_CA) && a->type == CKA_VALUE) {
        value = h == H_CERT ? t.cert : t.ca;
        len = h == H_CERT ? t.cert_len : t.ca_len;
    } else if (h == H_PUB && a->type == CKA_EC_POINT) {
        value = t.point;
        len = t.point_len;
    } else {
        a->ulValueLen = CK_UNAVAILABLE_INFORMATION;
        return CKR_ATTRIBUTE_TYPE_INVALID;
    }
    if (a->pValue != NULL) {
        if (a->ulValueLen < len) {
            return CKR_BUFFER_TOO_SMALL;
        }
        memcpy(a->pValue, value, len);
    }
    a->ulValueLen = len;
    return CKR_OK;
}

static CK_RV tok_SignInit(CK_SESSION_HANDLE s, CK_MECHANISM_PTR m, CK_OBJECT_HANDLE k)
{
    (void) s;
    return (m->mechanism == CKM_ECDSA && k == H_PRIV) ? CKR_OK : CKR_MECHANISM_INVALID;
}

static CK_RV tok_Sign(CK_SESSION_HANDLE s, CK_BYTE_PTR data, CK_ULONG len,
                    CK_BYTE_PTR sig, CK_ULONG_PTR sig_len)
{
    psa_algorithm_t alg = len == 48 ? PSA_ALG_ECDSA(PSA_ALG_SHA_384) : PSA_ALG_ECDSA(PSA_ALG_SHA_256);
    psa_key_id_t key = t.key;
    psa_status_t st;
    size_t out = 0;

    (void) s;
    if (t.lazy && import_key(&key) != PSA_SUCCESS) {
        return CKR_DEVICE_ERROR;
    }
    /* The inner PSA call. */
    st = psa_sign_hash(key, alg, data, len, sig, *sig_len, &out);
    if (t.lazy) {
        psa_destroy_key(key);
    }
    log_event("psa_token.signed", "\"mode\":\"%s\",\"inside_driver\":%s,\"status\":%d",
              t.lazy ? "lazy" : "eager", iotc_p11_driver_signing() ? "true" : "false", (int) st);
    if (st != PSA_SUCCESS) {
        return CKR_DEVICE_ERROR;
    }
    *sig_len = out;
    return CKR_OK;
}

static CK_FUNCTION_LIST functions;

CK_RV psa_token_GetFunctionList(CK_FUNCTION_LIST_PTR_PTR list)
{
    functions.version.major = 2;
    functions.version.minor = 40;
    functions.C_Initialize = tok_Initialize;
    functions.C_Finalize = tok_Finalize;
    functions.C_GetSlotList = tok_GetSlotList;
    functions.C_GetTokenInfo = tok_GetTokenInfo;
    functions.C_OpenSession = tok_OpenSession;
    functions.C_CloseSession = tok_CloseSession;
    functions.C_Login = tok_Login;
    functions.C_FindObjectsInit = tok_FindObjectsInit;
    functions.C_FindObjects = tok_FindObjects;
    functions.C_FindObjectsFinal = tok_FindObjectsFinal;
    functions.C_GetAttributeValue = tok_GetAttributeValue;
    functions.C_SignInit = tok_SignInit;
    functions.C_Sign = tok_Sign;
    *list = &functions;
    return CKR_OK;
}
