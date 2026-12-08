/*
 * The identity's PKCS#11 side: p11.h describes it.
 */
#include "p11.h"

#include <string.h>

#include <mbedtls/platform.h>
#include <p11-kit/pkcs11.h>

static CK_FUNCTION_LIST_PTR f;
static CK_SESSION_HANDLE session = CK_INVALID_HANDLE;
static CK_OBJECT_HANDLE key = CK_INVALID_HANDLE;
static size_t key_bits;
static uint8_t point[IOTC_P11_POINT_MAX];
static size_t point_len;

/* PKCS#11 takes inputs through non-const pointers; it never writes them. */
static void *in(const void *p)
{
    union {
        const void *c;
        void *m;
    } u;

    u.c = p;
    return u.m;
}

/* The object of this class and label, or CK_INVALID_HANDLE. The class is
 * checked again: some tokens search by label only. */
static CK_OBJECT_HANDLE find(CK_OBJECT_CLASS cls, const char *label, size_t label_len)
{
    CK_ATTRIBUTE tmpl[2];
    CK_OBJECT_CLASS found = (CK_OBJECT_CLASS)-1;
    CK_ATTRIBUTE get = { CKA_CLASS, &found, sizeof(found) };
    CK_OBJECT_HANDLE h = CK_INVALID_HANDLE;
    CK_ULONG n = 0;

    tmpl[0].type = CKA_CLASS;
    tmpl[0].pValue = &cls;
    tmpl[0].ulValueLen = sizeof(cls);
    tmpl[1].type = CKA_LABEL;
    tmpl[1].pValue = in(label);
    tmpl[1].ulValueLen = label_len;
    if (f->C_FindObjectsInit(session, tmpl, 2) != CKR_OK) {
        return CK_INVALID_HANDLE;
    }
    if (f->C_FindObjects(session, &h, 1, &n) != CKR_OK || n != 1U) {
        h = CK_INVALID_HANDLE;
    }
    (void)f->C_FindObjectsFinal(session);
    if (h != CK_INVALID_HANDLE && (f->C_GetAttributeValue(session, h, &get, 1) != CKR_OK || found != cls)) {
        h = CK_INVALID_HANDLE;
    }
    return h;
}

/* An attribute in an allocation of its own size: the size first, then the
 * value, as some tokens want the exact size. */
static CK_RV read_alloc(CK_OBJECT_HANDLE h, CK_ATTRIBUTE_TYPE type, uint8_t **buf, size_t *len)
{
    CK_ATTRIBUTE a = { type, NULL, 0 };
    CK_RV rv = f->C_GetAttributeValue(session, h, &a, 1);

    if (rv == CKR_OK) {
        *buf = a.ulValueLen != 0U ? mbedtls_calloc(1, a.ulValueLen) : NULL;
        rv = *buf != NULL ? CKR_OK : CKR_HOST_MEMORY;
    }
    if (rv == CKR_OK) {
        a.pValue = *buf;
        rv = f->C_GetAttributeValue(session, h, &a, 1);
    }
    if (rv == CKR_OK) {
        *len = a.ulValueLen;
    } else if (*buf != NULL) {
        mbedtls_free(*buf);
        *buf = NULL;
    }
    return rv;
}

/* The slot whose token has this label, padded with spaces as PKCS#11
 * stores it; with no label, the first slot with a token, which then needs
 * a login if a PIN is given: a token with one slot may not describe
 * itself. */
static CK_RV find_slot(const char *label, const char *pin, CK_SLOT_ID *slot, CK_FLAGS *flags)
{
    CK_SLOT_ID *slots;
    CK_ULONG n = 0;
    size_t len = label != NULL ? strlen(label) : 0U;
    CK_RV rv;

    if (len > 32U) {
        return CKR_ARGUMENTS_BAD;
    }
    /* Count, then list: a token library may have any number of slots, and
     * after CKR_BUFFER_TOO_SMALL the list is undefined (PKCS#11, 5.5). */
    rv = f->C_GetSlotList(CK_TRUE, NULL, &n);
    if (rv != CKR_OK) {
        return rv;
    }
    if (n == 0U) {
        return CKR_TOKEN_NOT_PRESENT;
    }
    slots = mbedtls_calloc(n, sizeof(*slots));
    if (slots == NULL) {
        return CKR_HOST_MEMORY;
    }
    rv = f->C_GetSlotList(CK_TRUE, slots, &n);
    if (rv == CKR_OK) {
        rv = CKR_TOKEN_NOT_PRESENT;
        if (label == NULL) {
            *slot = slots[0];
            *flags = pin != NULL ? CKF_LOGIN_REQUIRED : 0U;
            rv = CKR_OK;
        }
        for (CK_ULONG i = 0; label != NULL && i < n; i++) {
            CK_TOKEN_INFO info;
            size_t j;

            memset(&info, 0, sizeof(info));
            if (f->C_GetTokenInfo(slots[i], &info) != CKR_OK || memcmp(info.label, label, len) != 0) {
                continue;
            }
            for (j = len; j < sizeof(info.label) && info.label[j] == ' '; j++) {
            }
            if (j == sizeof(info.label)) {
                *slot = slots[i];
                *flags = info.flags;
                rv = CKR_OK;
                break;
            }
        }
    }
    mbedtls_free(slots);
    return rv;
}

/* "<key>-ca" for the first CA certificate, then "<key>-ca-2" and so on. */
static size_t ca_label(char *buf, size_t cap, const char *key_label, unsigned int n)
{
    size_t len = strlen(key_label);

    if (len + 6U > cap) {
        return 0;
    }
    memcpy(buf, key_label, len + 1U);
    memcpy(&buf[len], "-ca", sizeof("-ca"));
    len += 3U;
    if (n > 1U) {
        buf[len++] = '-';
        buf[len++] = (char)('0' + n);   /* IOTC_ID_CA_MAX < 10 */
        buf[len] = '\0';
    }
    return len;
}

iotc_id_check_t iotc_p11_open(void *functions, const iotc_identity_config_t *cfg, iotc_p11_certs_t *certs,
                              uint32_t *rv_out)
{
    CK_SLOT_ID slot = 0;
    CK_FLAGS flags = 0;
    CK_OBJECT_HANDLE h;
    char label[72];
    CK_RV rv;

    memset(certs, 0, sizeof(*certs));
    *rv_out = 0;
    f = (CK_FUNCTION_LIST_PTR)functions;
    rv = f->C_Initialize(NULL);
    if (rv != CKR_OK && rv != CKR_CRYPTOKI_ALREADY_INITIALIZED) {
        *rv_out = (uint32_t)rv;
        f = NULL;
        return IOTC_ID_TOKEN_LIBRARY;
    }
    rv = find_slot(cfg->token_label, cfg->pin, &slot, &flags);
    if (rv != CKR_OK) {
        *rv_out = (uint32_t)rv;
        return IOTC_ID_TOKEN;
    }
    /* Read-only: the client never changes the token (ID-4). */
    rv = f->C_OpenSession(slot, CKF_SERIAL_SESSION, NULL, NULL, &session);
    if (rv != CKR_OK) {
        *rv_out = (uint32_t)rv;
        return IOTC_ID_TOKEN;
    }
    if ((flags & CKF_LOGIN_REQUIRED) != 0U) {
        rv = cfg->pin != NULL ? f->C_Login(session, CKU_USER, in(cfg->pin), strlen(cfg->pin))
                              : CKR_PIN_INCORRECT;
        if (rv != CKR_OK && rv != CKR_USER_ALREADY_LOGGED_IN) {
            *rv_out = (uint32_t)rv;
            return IOTC_ID_LOGIN;
        }
    }
    key = cfg->key_label != NULL ? find(CKO_PRIVATE_KEY, cfg->key_label, strlen(cfg->key_label)) : CK_INVALID_HANDLE;
    if (key == CK_INVALID_HANDLE) {
        *rv_out = (uint32_t)CKR_KEY_HANDLE_INVALID;
        return IOTC_ID_KEY;
    }
    h = find(CKO_CERTIFICATE, cfg->key_label, strlen(cfg->key_label));
    rv = h != CK_INVALID_HANDLE ? read_alloc(h, CKA_VALUE, &certs->der[0], &certs->len[0])
                                : CKR_OBJECT_HANDLE_INVALID;
    if (rv != CKR_OK) {
        *rv_out = (uint32_t)rv;
        return IOTC_ID_CERTIFICATE;
    }
    certs->n = 1;
    /* The CA certificates stored with it, in order, up to the first gap. */
    for (unsigned int i = 1; i <= IOTC_ID_CA_MAX; i++) {
        size_t len = ca_label(label, sizeof(label), cfg->key_label, i);

        h = len != 0U ? find(CKO_CERTIFICATE, label, len) : CK_INVALID_HANDLE;
        if (h == CK_INVALID_HANDLE) {
            break;
        }
        rv = read_alloc(h, CKA_VALUE, &certs->der[i], &certs->len[i]);
        if (rv != CKR_OK) {
            *rv_out = (uint32_t)rv;
            return IOTC_ID_CERTIFICATE;
        }
        certs->n++;
    }
    return IOTC_ID_OK;
}

int iotc_p11_sign(const uint8_t *hash, size_t hash_len, uint8_t *sig, size_t sig_size, size_t *sig_len)
{
    CK_MECHANISM mech = { CKM_ECDSA, NULL, 0 };
    CK_ULONG out = sig_size;

    if (f == NULL || f->C_SignInit(session, &mech, key) != CKR_OK ||
        f->C_Sign(session, in(hash), hash_len, sig, &out) != CKR_OK) {
        return -1;
    }
    *sig_len = out;
    return 0;
}

void iotc_p11_close(iotc_p11_certs_t *certs)
{
    if (f != NULL) {
        if (session != CK_INVALID_HANDLE) {
            (void)f->C_CloseSession(session);
        }
        (void)f->C_Finalize(NULL);
    }
    f = NULL;
    session = CK_INVALID_HANDLE;
    key = CK_INVALID_HANDLE;
    key_bits = 0;
    point_len = 0;
    for (unsigned int i = 0; i < certs->n; i++) {
        mbedtls_free(certs->der[i]);
    }
    memset(certs, 0, sizeof(*certs));
}

void iotc_p11_set_public_key(size_t bits, const uint8_t *p, size_t len)
{
    key_bits = bits;
    point_len = len <= sizeof(point) ? len : 0U;
    memcpy(point, p, point_len);
}

size_t iotc_p11_key_bits(void)
{
    return key_bits;
}

const uint8_t *iotc_p11_point(size_t *len)
{
    *len = point_len;
    return point;
}
