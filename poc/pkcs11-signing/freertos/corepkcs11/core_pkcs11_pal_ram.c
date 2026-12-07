/*
 * PoC-1, part 3: corePKCS11's storage (its PAL), read-only, in RAM.
 *
 * The firmware hands over the objects from its configuration blob before
 * C_Initialize (corepkcs11_pal_set_objects). There is no public key object:
 * the client takes the public key from the certificate. corePKCS11 decides
 * an object's class from its value: a key in DER, or a certificate.
 *
 * This is test code: the private key is plain memory.
 */
#include <string.h>

#include "core_pkcs11_config.h"
#include "core_pkcs11_config_defaults.h"
#include "core_pkcs11.h"
#include "core_pkcs11_pal.h"

typedef struct {
    const char *label;
    const uint8_t *value;
    size_t len;
    CK_BBOOL is_private;
} ram_object_t;

static ram_object_t objects[] = {
    { "idevid", NULL, 0, CK_TRUE },        /* the private key, DER */
    { "idevid-cert", NULL, 0, CK_FALSE },  /* the IDevID, DER */
    { "idevid-ca", NULL, 0, CK_FALSE },    /* the issuing CA, DER */
};

#define OBJECT_COUNT (sizeof(objects) / sizeof(objects[0]))

void corepkcs11_pal_set_objects(const uint8_t *key, size_t key_len, const uint8_t *cert,
                                size_t cert_len, const uint8_t *ca, size_t ca_len)
{
    objects[0].value = key;
    objects[0].len = key_len;
    objects[1].value = cert;
    objects[1].len = cert_len;
    objects[2].value = ca;
    objects[2].len = ca_len;
}

CK_RV PKCS11_PAL_Initialize(void)
{
    return CKR_OK;
}

/* Read-only: the client never changes the token (ID-4). */
CK_OBJECT_HANDLE PKCS11_PAL_SaveObject(CK_ATTRIBUTE_PTR label, CK_BYTE_PTR data, CK_ULONG len)
{
    (void) label;
    (void) data;
    (void) len;
    return CK_INVALID_HANDLE;
}

CK_RV PKCS11_PAL_DestroyObject(CK_OBJECT_HANDLE handle)
{
    (void) handle;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

CK_OBJECT_HANDLE PKCS11_PAL_FindObject(CK_BYTE_PTR label, CK_ULONG len)
{
    for (size_t i = 0; i < OBJECT_COUNT; i++) {
        if (objects[i].value != NULL && strlen(objects[i].label) == len
            && memcmp(objects[i].label, label, len) == 0) {
            return (CK_OBJECT_HANDLE) (i + 1);
        }
    }
    return CK_INVALID_HANDLE;
}

CK_RV PKCS11_PAL_GetObjectValue(CK_OBJECT_HANDLE handle, CK_BYTE_PTR *data, CK_ULONG_PTR len,
                                CK_BBOOL *is_private)
{
    if (handle < 1 || handle > OBJECT_COUNT || objects[handle - 1].value == NULL) {
        return CKR_KEY_HANDLE_INVALID;
    }
    *data = (CK_BYTE_PTR) objects[handle - 1].value;
    *len = objects[handle - 1].len;
    *is_private = objects[handle - 1].is_private;
    return CKR_OK;
}

void PKCS11_PAL_GetObjectValueCleanup(CK_BYTE_PTR data, CK_ULONG len)
{
    /* The values are the blob's own memory. */
    (void) data;
    (void) len;
}
