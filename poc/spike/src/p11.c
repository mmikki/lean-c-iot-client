/*
 * PoC-1: the device identity in a PKCS#11 token. See p11.h.
 */
#include "p11.h"

#include <stdio.h>
#include <string.h>

#include <mbedtls/platform.h>
#include <p11-kit/pkcs11.h>

#include "log.h"
#include "platform.h"

/* P11_NO_DLOPEN: no shared libraries, as on FreeRTOS. Only the token linked
 * in (P11_BUILTIN_TOKEN) can be used. */
#if !defined(P11_NO_DLOPEN)
#include <dlfcn.h>
static void *lib;
#endif
static CK_FUNCTION_LIST_PTR f;
static CK_SESSION_HANDLE session = CK_INVALID_HANDLE;
static CK_OBJECT_HANDLE key = CK_INVALID_HANDLE;
static p11_identity_t *driver_identity;

#if defined(P11_BUILTIN_TOKEN)
/* A token linked in, selected with the module name "builtin": by default
 * src/psa_token.c; on FreeRTOS with Mbed TLS 3.6, corePKCS11
 * (-DP11_BUILTIN_TOKEN=C_GetFunctionList). */
#if P11_BUILTIN_TOKEN + 0 == 1   /* defined without a value */
#undef P11_BUILTIN_TOKEN
#define P11_BUILTIN_TOKEN psa_token_GetFunctionList
#endif
CK_RV P11_BUILTIN_TOKEN(CK_FUNCTION_LIST_PTR_PTR list);
#endif

p11_identity_t *p11_driver_identity(void)
{
    return driver_identity;
}

static int fail(const char *what, CK_RV rv)
{
    log_event("p11.error", "\"step\":\"%s\",\"rv\":%lu", what, (unsigned long) rv);
    return -1;
}

/* The object of this class and label, or CK_INVALID_HANDLE. The class is
 * checked again afterwards: corePKCS11 searches by label only. */
static CK_OBJECT_HANDLE find(CK_OBJECT_CLASS cls, const char *label)
{
    CK_ATTRIBUTE tmpl[] = {
        { CKA_CLASS, &cls, sizeof(cls) },
        { CKA_LABEL, (void *) label, strlen(label) },
    };
    CK_OBJECT_CLASS found = (CK_OBJECT_CLASS) -1;
    CK_ATTRIBUTE get = { CKA_CLASS, &found, sizeof(found) };
    CK_OBJECT_HANDLE h = CK_INVALID_HANDLE;
    CK_ULONG n = 0;

    if (f->C_FindObjectsInit(session, tmpl, 2) != CKR_OK) {
        return CK_INVALID_HANDLE;
    }
    if (f->C_FindObjects(session, &h, 1, &n) != CKR_OK || n != 1) {
        h = CK_INVALID_HANDLE;
    }
    f->C_FindObjectsFinal(session);
    if (h != CK_INVALID_HANDLE
        && (f->C_GetAttributeValue(session, h, &get, 1) != CKR_OK || found != cls)) {
        h = CK_INVALID_HANDLE;
    }
    return h;
}

/* Asks for the size first, then reads exactly that much: corePKCS11 wants
 * the exact size for some attributes. */
static int read_attr(CK_OBJECT_HANDLE h, CK_ATTRIBUTE_TYPE type, uint8_t *buf,
                     size_t size, size_t *len)
{
    CK_ATTRIBUTE a = { type, NULL, 0 };
    CK_RV rv = f->C_GetAttributeValue(session, h, &a, 1);

    if (rv == CKR_OK && a.ulValueLen > size) {
        rv = CKR_BUFFER_TOO_SMALL;
    }
    if (rv == CKR_OK) {
        a.pValue = buf;
        rv = f->C_GetAttributeValue(session, h, &a, 1);
    }
    if (rv != CKR_OK) {
        return fail("C_GetAttributeValue", rv);
    }
    *len = a.ulValueLen;
    return 0;
}

/* An attribute in an allocation of its own size. */
static int read_attr_alloc(CK_OBJECT_HANDLE h, CK_ATTRIBUTE_TYPE type, uint8_t **buf, size_t *len)
{
    CK_ATTRIBUTE a = { type, NULL, 0 };
    CK_RV rv = f->C_GetAttributeValue(session, h, &a, 1);

    if (rv == CKR_OK && (a.ulValueLen == 0 || (*buf = mbedtls_calloc(1, a.ulValueLen)) == NULL)) {
        rv = CKR_HOST_MEMORY;
    }
    if (rv == CKR_OK) {
        a.pValue = *buf;
        rv = f->C_GetAttributeValue(session, h, &a, 1);
    }
    if (rv != CKR_OK) {
        return fail("C_GetAttributeValue", rv);
    }
    *len = a.ulValueLen;
    return 0;
}

/* With token_label NULL, the first slot. corePKCS11 has one slot, and its
 * C_GetTokenInfo returns CKR_OK without filling anything in. */
static int find_slot(const char *token_label, CK_SLOT_ID *slot, CK_FLAGS *flags)
{
    CK_SLOT_ID slots[16];
    CK_ULONG n = 16;
    char padded[32];
    size_t len = token_label ? strlen(token_label) : 0;
    CK_RV rv;

    if (len > sizeof(padded)) {
        return fail("token label too long", CKR_ARGUMENTS_BAD);
    }
    memset(padded, ' ', sizeof(padded));
    if (token_label != NULL) {
        /* Not memcpy(padded, NULL, 0): the compiler would then assume
         * token_label is never NULL and drop the check below. */
        memcpy(padded, token_label, len);
    }

    rv = f->C_GetSlotList(CK_TRUE, slots, &n);
    if (rv != CKR_OK) {
        return fail("C_GetSlotList", rv);
    }
    if (token_label == NULL && n > 0) {
        *slot = slots[0];
        *flags = 0;
        return 0;
    }
    for (CK_ULONG i = 0; i < n; i++) {
        CK_TOKEN_INFO info;
        memset(&info, 0, sizeof(info));
        if (f->C_GetTokenInfo(slots[i], &info) == CKR_OK
            && memcmp(info.label, padded, sizeof(padded)) == 0) {
            *slot = slots[i];
            *flags = info.flags;
            return 0;
        }
    }
    return fail("token not found", CKR_TOKEN_NOT_PRESENT);
}

int p11_open(p11_identity_t *id, const char *module, const p11_labels_t *labels,
             const char *pin)
{
    const char *token_label = labels->token, *key_label = labels->key;
    CK_C_GetFunctionList get_list;
    CK_SLOT_ID slot;
    CK_FLAGS flags;
    CK_OBJECT_HANDLE h;
    char ca_label[64];
    int login = 0;
    uint8_t ec_point[P11_MAX_POINT + 4];
    size_t len;
    CK_RV rv;

    memset(id, 0, sizeof(*id));
    get_list = NULL;
#if defined(P11_BUILTIN_TOKEN)
    if (strcmp(module, "builtin") == 0) {
        get_list = P11_BUILTIN_TOKEN;
    }
#endif
#if !defined(P11_NO_DLOPEN)
    if (get_list == NULL) {
        lib = dlopen(module, RTLD_NOW | RTLD_LOCAL);
        if (lib == NULL) {
            log_event("p11.error", "\"step\":\"dlopen\",\"error\":\"%s\"", dlerror());
            return -1;
        }
        get_list = (CK_C_GetFunctionList) dlsym(lib, "C_GetFunctionList");
    }
#endif
    if (get_list == NULL || get_list(&f) != CKR_OK) {
        return fail("C_GetFunctionList", CKR_GENERAL_ERROR);
    }
    rv = f->C_Initialize(NULL);
    if (rv != CKR_OK) {
        return fail("C_Initialize", rv);
    }
    if (find_slot(token_label, &slot, &flags) != 0) {
        return -1;
    }

    /* Read-only: the client never changes the token (ID-4). */
    rv = f->C_OpenSession(slot, CKF_SERIAL_SESSION, NULL, NULL, &session);
    if (rv != CKR_OK) {
        return fail("C_OpenSession", rv);
    }
    /* Without token information, log in only if there is a PIN. */
    if ((flags & CKF_LOGIN_REQUIRED) || (token_label == NULL && pin != NULL)) {
        if (pin == NULL) {
            return fail("token needs a PIN", CKR_PIN_INCORRECT);
        }
        rv = f->C_Login(session, CKU_USER, (CK_UTF8CHAR_PTR) pin, strlen(pin));
        if (rv != CKR_OK && rv != CKR_USER_ALREADY_LOGGED_IN) {
            return fail("C_Login", rv);
        }
        login = 1;
    }

    key = find(CKO_PRIVATE_KEY, key_label);
    if (key == CK_INVALID_HANDLE) {
        return fail("private key not found", CKR_KEY_HANDLE_INVALID);
    }

    h = find(CKO_CERTIFICATE, labels->cert ? labels->cert : key_label);
    if (h == CK_INVALID_HANDLE) {
        return fail("certificate not found", CKR_OBJECT_HANDLE_INVALID);
    }
    if (read_attr_alloc(h, CKA_VALUE, &id->cert, &id->cert_len) != 0) {
        return -1;
    }

    if (labels->ca != NULL) {
        snprintf(ca_label, sizeof(ca_label), "%s", labels->ca);
    } else {
        snprintf(ca_label, sizeof(ca_label), "%s-ca", key_label);
    }
    h = find(CKO_CERTIFICATE, ca_label);
    if (h != CK_INVALID_HANDLE
        && read_attr_alloc(h, CKA_VALUE, &id->chain, &id->chain_len) != 0) {
        return -1;
    }

    /* The public key, as PSA exports it: the uncompressed point. PKCS#11
     * wraps it in a DER OCTET STRING (04 len point). A token may have no
     * public key object (a secure element, or corePKCS11 here); then the
     * caller takes it from the certificate. */
    h = find(CKO_PUBLIC_KEY, key_label);
    if (h != CK_INVALID_HANDLE) {
        if (read_attr(h, CKA_EC_POINT, ec_point, sizeof(ec_point), &len) != 0) {
            return -1;
        }
        if (len < 3 || ec_point[0] != 0x04 || ec_point[1] != len - 2 || ec_point[2] != 0x04) {
            return fail("unexpected CKA_EC_POINT format", CKR_ATTRIBUTE_VALUE_INVALID);
        }
        if (p11_set_public_key(id, ec_point + 2, len - 2) != 0) {
            return -1;
        }
    }

    driver_identity = id;
    log_event("p11.opened", "\"token\":\"%s\",\"key\":\"%s\",\"bits\":%lu,"
              "\"public_key\":\"%s\",\"chain\":%s,\"login\":%s",
              token_label ? token_label : "", key_label, (unsigned long) id->bits,
              id->point_len ? "token" : "certificate", id->chain_len ? "true" : "false",
              login ? "true" : "false");
    return 0;
}

int p11_set_public_key(p11_identity_t *id, const uint8_t *point, size_t len)
{
    if (len < 1 || len > sizeof(id->point) || point[0] != 0x04) {
        return fail("unexpected public key format", CKR_ATTRIBUTE_VALUE_INVALID);
    }
    id->bits = (len - 1) / 2 * 8;
    if (id->bits != 256 && id->bits != 384) {
        id->bits = 0;
        return fail("unsupported curve", CKR_KEY_TYPE_INCONSISTENT);
    }
    memcpy(id->point, point, len);
    id->point_len = len;
    return 0;
}

int p11_sign(p11_identity_t *id, const uint8_t *hash, size_t hash_len,
             uint8_t *sig, size_t sig_size, size_t *sig_len)
{
    CK_MECHANISM mech = { CKM_ECDSA, NULL, 0 };
    CK_ULONG out = sig_size;
    uint64_t start = poc_now_us(), took;
    CK_RV rv;

    rv = f->C_SignInit(session, &mech, key);
    if (rv != CKR_OK) {
        return fail("C_SignInit", rv);
    }
    rv = f->C_Sign(session, (CK_BYTE_PTR) hash, hash_len, sig, &out);
    if (rv != CKR_OK) {
        return fail("C_Sign", rv);
    }
    took = poc_now_us() - start;
    *sig_len = out;
    id->sign_count++;
    id->sign_us_last = took;
    if (took > id->sign_us_max) {
        id->sign_us_max = took;
    }
    log_event("p11.signed", "\"hash_len\":%lu,\"sig_len\":%lu,\"us\":%llu",
              (unsigned long) hash_len, (unsigned long) out, (unsigned long long) took);
    return 0;
}

void p11_close(p11_identity_t *id)
{
    driver_identity = NULL;
    if (f != NULL) {
        if (session != CK_INVALID_HANDLE) {
            f->C_CloseSession(session);
        }
        f->C_Finalize(NULL);
    }
#if !defined(P11_NO_DLOPEN)
    if (lib != NULL) {
        dlclose(lib);
    }
    lib = NULL;
#endif
    session = CK_INVALID_HANDLE;
    key = CK_INVALID_HANDLE;
    f = NULL;
    mbedtls_free(id->cert);
    mbedtls_free(id->chain);
    memset(id, 0, sizeof(*id));
}
