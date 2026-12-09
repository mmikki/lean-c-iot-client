/*
 * The token's PKCS#11 function list (iotc_token.h): what token.c
 * implements, and CKR_FUNCTION_NOT_SUPPORTED for the rest, each with the
 * type its pointer has, as PKCS#11 asks of a library. Among the rest is
 * everything that would write to the token (ID-4) and everything that
 * would let a key out (ID-3). The stubs were generated from p11-kit's
 * pkcs11.h, CK_FUNCTION_LIST_'s order.
 */
#include "token_private.h"

static CK_RV no_GetMechanismList(CK_SLOT_ID slot_id, CK_MECHANISM_TYPE *mechanism_list, unsigned long *count)
{
    (void)slot_id; (void)mechanism_list; (void)count;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_GetMechanismInfo(CK_SLOT_ID slot_id, CK_MECHANISM_TYPE type, CK_MECHANISM_INFO *info)
{
    (void)slot_id; (void)type; (void)info;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_InitToken(CK_SLOT_ID slot_id, unsigned char *pin, unsigned long pin_len, unsigned char *label)
{
    (void)slot_id; (void)pin; (void)pin_len; (void)label;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_InitPIN(CK_SESSION_HANDLE session, unsigned char *pin, unsigned long pin_len)
{
    (void)session; (void)pin; (void)pin_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_SetPIN(CK_SESSION_HANDLE session, unsigned char *old_pin, unsigned long old_len, unsigned char *new_pin, unsigned long new_len)
{
    (void)session; (void)old_pin; (void)old_len; (void)new_pin; (void)new_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_GetOperationState(CK_SESSION_HANDLE session, unsigned char *operation_state, unsigned long *operation_state_len)
{
    (void)session; (void)operation_state; (void)operation_state_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_SetOperationState(CK_SESSION_HANDLE session, unsigned char *operation_state, unsigned long operation_state_len, CK_OBJECT_HANDLE encryption_key, CK_OBJECT_HANDLE authentication_key)
{
    (void)session; (void)operation_state; (void)operation_state_len; (void)encryption_key; (void)authentication_key;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_CreateObject(CK_SESSION_HANDLE session, CK_ATTRIBUTE *templ, unsigned long count, CK_OBJECT_HANDLE *object)
{
    (void)session; (void)templ; (void)count; (void)object;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_CopyObject(CK_SESSION_HANDLE session, CK_OBJECT_HANDLE object, CK_ATTRIBUTE *templ, unsigned long count, CK_OBJECT_HANDLE *new_object)
{
    (void)session; (void)object; (void)templ; (void)count; (void)new_object;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_DestroyObject(CK_SESSION_HANDLE session, CK_OBJECT_HANDLE object)
{
    (void)session; (void)object;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_GetObjectSize(CK_SESSION_HANDLE session, CK_OBJECT_HANDLE object, unsigned long *size)
{
    (void)session; (void)object; (void)size;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_SetAttributeValue(CK_SESSION_HANDLE session, CK_OBJECT_HANDLE object, CK_ATTRIBUTE *templ, unsigned long count)
{
    (void)session; (void)object; (void)templ; (void)count;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_EncryptInit(CK_SESSION_HANDLE session, CK_MECHANISM *mechanism, CK_OBJECT_HANDLE key)
{
    (void)session; (void)mechanism; (void)key;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_Encrypt(CK_SESSION_HANDLE session, unsigned char *data, unsigned long data_len, unsigned char *encrypted_data, unsigned long *encrypted_data_len)
{
    (void)session; (void)data; (void)data_len; (void)encrypted_data; (void)encrypted_data_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_EncryptUpdate(CK_SESSION_HANDLE session, unsigned char *part, unsigned long part_len, unsigned char *encrypted_part, unsigned long *encrypted_part_len)
{
    (void)session; (void)part; (void)part_len; (void)encrypted_part; (void)encrypted_part_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_EncryptFinal(CK_SESSION_HANDLE session, unsigned char *last_encrypted_part, unsigned long *last_encrypted_part_len)
{
    (void)session; (void)last_encrypted_part; (void)last_encrypted_part_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_DecryptInit(CK_SESSION_HANDLE session, CK_MECHANISM *mechanism, CK_OBJECT_HANDLE key)
{
    (void)session; (void)mechanism; (void)key;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_Decrypt(CK_SESSION_HANDLE session, unsigned char *encrypted_data, unsigned long encrypted_data_len, unsigned char *data, unsigned long *data_len)
{
    (void)session; (void)encrypted_data; (void)encrypted_data_len; (void)data; (void)data_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_DecryptUpdate(CK_SESSION_HANDLE session, unsigned char *encrypted_part, unsigned long encrypted_part_len, unsigned char *part, unsigned long *part_len)
{
    (void)session; (void)encrypted_part; (void)encrypted_part_len; (void)part; (void)part_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_DecryptFinal(CK_SESSION_HANDLE session, unsigned char *last_part, unsigned long *last_part_len)
{
    (void)session; (void)last_part; (void)last_part_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_DigestInit(CK_SESSION_HANDLE session, CK_MECHANISM *mechanism)
{
    (void)session; (void)mechanism;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_Digest(CK_SESSION_HANDLE session, unsigned char *data, unsigned long data_len, unsigned char *digest, unsigned long *digest_len)
{
    (void)session; (void)data; (void)data_len; (void)digest; (void)digest_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_DigestUpdate(CK_SESSION_HANDLE session, unsigned char *part, unsigned long part_len)
{
    (void)session; (void)part; (void)part_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_DigestKey(CK_SESSION_HANDLE session, CK_OBJECT_HANDLE key)
{
    (void)session; (void)key;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_DigestFinal(CK_SESSION_HANDLE session, unsigned char *digest, unsigned long *digest_len)
{
    (void)session; (void)digest; (void)digest_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_SignUpdate(CK_SESSION_HANDLE session, unsigned char *part, unsigned long part_len)
{
    (void)session; (void)part; (void)part_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_SignFinal(CK_SESSION_HANDLE session, unsigned char *signature, unsigned long *signature_len)
{
    (void)session; (void)signature; (void)signature_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_SignRecoverInit(CK_SESSION_HANDLE session, CK_MECHANISM *mechanism, CK_OBJECT_HANDLE key)
{
    (void)session; (void)mechanism; (void)key;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_SignRecover(CK_SESSION_HANDLE session, unsigned char *data, unsigned long data_len, unsigned char *signature, unsigned long *signature_len)
{
    (void)session; (void)data; (void)data_len; (void)signature; (void)signature_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_VerifyInit(CK_SESSION_HANDLE session, CK_MECHANISM *mechanism, CK_OBJECT_HANDLE key)
{
    (void)session; (void)mechanism; (void)key;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_Verify(CK_SESSION_HANDLE session, unsigned char *data, unsigned long data_len, unsigned char *signature, unsigned long signature_len)
{
    (void)session; (void)data; (void)data_len; (void)signature; (void)signature_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_VerifyUpdate(CK_SESSION_HANDLE session, unsigned char *part, unsigned long part_len)
{
    (void)session; (void)part; (void)part_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_VerifyFinal(CK_SESSION_HANDLE session, unsigned char *signature, unsigned long signature_len)
{
    (void)session; (void)signature; (void)signature_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_VerifyRecoverInit(CK_SESSION_HANDLE session, CK_MECHANISM *mechanism, CK_OBJECT_HANDLE key)
{
    (void)session; (void)mechanism; (void)key;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_VerifyRecover(CK_SESSION_HANDLE session, unsigned char *signature, unsigned long signature_len, unsigned char *data, unsigned long *data_len)
{
    (void)session; (void)signature; (void)signature_len; (void)data; (void)data_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_DigestEncryptUpdate(CK_SESSION_HANDLE session, unsigned char *part, unsigned long part_len, unsigned char *encrypted_part, unsigned long *encrypted_part_len)
{
    (void)session; (void)part; (void)part_len; (void)encrypted_part; (void)encrypted_part_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_DecryptDigestUpdate(CK_SESSION_HANDLE session, unsigned char *encrypted_part, unsigned long encrypted_part_len, unsigned char *part, unsigned long *part_len)
{
    (void)session; (void)encrypted_part; (void)encrypted_part_len; (void)part; (void)part_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_SignEncryptUpdate(CK_SESSION_HANDLE session, unsigned char *part, unsigned long part_len, unsigned char *encrypted_part, unsigned long *encrypted_part_len)
{
    (void)session; (void)part; (void)part_len; (void)encrypted_part; (void)encrypted_part_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_DecryptVerifyUpdate(CK_SESSION_HANDLE session, unsigned char *encrypted_part, unsigned long encrypted_part_len, unsigned char *part, unsigned long *part_len)
{
    (void)session; (void)encrypted_part; (void)encrypted_part_len; (void)part; (void)part_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_GenerateKey(CK_SESSION_HANDLE session, CK_MECHANISM *mechanism, CK_ATTRIBUTE *templ, unsigned long count, CK_OBJECT_HANDLE *key)
{
    (void)session; (void)mechanism; (void)templ; (void)count; (void)key;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_GenerateKeyPair(CK_SESSION_HANDLE session, CK_MECHANISM *mechanism, CK_ATTRIBUTE *public_key_template, unsigned long public_key_attribute_count, CK_ATTRIBUTE *private_key_template, unsigned long private_key_attribute_count, CK_OBJECT_HANDLE *public_key, CK_OBJECT_HANDLE *private_key)
{
    (void)session; (void)mechanism; (void)public_key_template; (void)public_key_attribute_count; (void)private_key_template; (void)private_key_attribute_count; (void)public_key; (void)private_key;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_WrapKey(CK_SESSION_HANDLE session, CK_MECHANISM *mechanism, CK_OBJECT_HANDLE wrapping_key, CK_OBJECT_HANDLE key, unsigned char *wrapped_key, unsigned long *wrapped_key_len)
{
    (void)session; (void)mechanism; (void)wrapping_key; (void)key; (void)wrapped_key; (void)wrapped_key_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_UnwrapKey(CK_SESSION_HANDLE session, CK_MECHANISM *mechanism, CK_OBJECT_HANDLE unwrapping_key, unsigned char *wrapped_key, unsigned long wrapped_key_len, CK_ATTRIBUTE *templ, unsigned long attribute_count, CK_OBJECT_HANDLE *key)
{
    (void)session; (void)mechanism; (void)unwrapping_key; (void)wrapped_key; (void)wrapped_key_len; (void)templ; (void)attribute_count; (void)key;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_DeriveKey(CK_SESSION_HANDLE session, CK_MECHANISM *mechanism, CK_OBJECT_HANDLE base_key, CK_ATTRIBUTE *templ, unsigned long attribute_count, CK_OBJECT_HANDLE *key)
{
    (void)session; (void)mechanism; (void)base_key; (void)templ; (void)attribute_count; (void)key;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_SeedRandom(CK_SESSION_HANDLE session, unsigned char *seed, unsigned long seed_len)
{
    (void)session; (void)seed; (void)seed_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_GenerateRandom(CK_SESSION_HANDLE session, unsigned char *random_data, unsigned long random_len)
{
    (void)session; (void)random_data; (void)random_len;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_GetFunctionStatus(CK_SESSION_HANDLE session)
{
    (void)session;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_CancelFunction(CK_SESSION_HANDLE session)
{
    (void)session;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_RV no_WaitForSlotEvent(CK_FLAGS flags, CK_SLOT_ID *slot, void *reserved)
{
    (void)flags; (void)slot; (void)reserved;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

static CK_FUNCTION_LIST functions = {
    .version = { 2, 40 },
    .C_Initialize = iotc_tok_Initialize,
    .C_Finalize = iotc_tok_Finalize,
    .C_GetInfo = iotc_tok_GetInfo,
    .C_GetFunctionList = C_GetFunctionList,
    .C_GetSlotList = iotc_tok_GetSlotList,
    .C_GetSlotInfo = iotc_tok_GetSlotInfo,
    .C_GetTokenInfo = iotc_tok_GetTokenInfo,
    .C_GetMechanismList = no_GetMechanismList,
    .C_GetMechanismInfo = no_GetMechanismInfo,
    .C_InitToken = no_InitToken,
    .C_InitPIN = no_InitPIN,
    .C_SetPIN = no_SetPIN,
    .C_OpenSession = iotc_tok_OpenSession,
    .C_CloseSession = iotc_tok_CloseSession,
    .C_CloseAllSessions = iotc_tok_CloseAllSessions,
    .C_GetSessionInfo = iotc_tok_GetSessionInfo,
    .C_GetOperationState = no_GetOperationState,
    .C_SetOperationState = no_SetOperationState,
    .C_Login = iotc_tok_Login,
    .C_Logout = iotc_tok_Logout,
    .C_CreateObject = no_CreateObject,
    .C_CopyObject = no_CopyObject,
    .C_DestroyObject = no_DestroyObject,
    .C_GetObjectSize = no_GetObjectSize,
    .C_GetAttributeValue = iotc_tok_GetAttributeValue,
    .C_SetAttributeValue = no_SetAttributeValue,
    .C_FindObjectsInit = iotc_tok_FindObjectsInit,
    .C_FindObjects = iotc_tok_FindObjects,
    .C_FindObjectsFinal = iotc_tok_FindObjectsFinal,
    .C_EncryptInit = no_EncryptInit,
    .C_Encrypt = no_Encrypt,
    .C_EncryptUpdate = no_EncryptUpdate,
    .C_EncryptFinal = no_EncryptFinal,
    .C_DecryptInit = no_DecryptInit,
    .C_Decrypt = no_Decrypt,
    .C_DecryptUpdate = no_DecryptUpdate,
    .C_DecryptFinal = no_DecryptFinal,
    .C_DigestInit = no_DigestInit,
    .C_Digest = no_Digest,
    .C_DigestUpdate = no_DigestUpdate,
    .C_DigestKey = no_DigestKey,
    .C_DigestFinal = no_DigestFinal,
    .C_SignInit = iotc_tok_SignInit,
    .C_Sign = iotc_tok_Sign,
    .C_SignUpdate = no_SignUpdate,
    .C_SignFinal = no_SignFinal,
    .C_SignRecoverInit = no_SignRecoverInit,
    .C_SignRecover = no_SignRecover,
    .C_VerifyInit = no_VerifyInit,
    .C_Verify = no_Verify,
    .C_VerifyUpdate = no_VerifyUpdate,
    .C_VerifyFinal = no_VerifyFinal,
    .C_VerifyRecoverInit = no_VerifyRecoverInit,
    .C_VerifyRecover = no_VerifyRecover,
    .C_DigestEncryptUpdate = no_DigestEncryptUpdate,
    .C_DecryptDigestUpdate = no_DecryptDigestUpdate,
    .C_SignEncryptUpdate = no_SignEncryptUpdate,
    .C_DecryptVerifyUpdate = no_DecryptVerifyUpdate,
    .C_GenerateKey = no_GenerateKey,
    .C_GenerateKeyPair = no_GenerateKeyPair,
    .C_WrapKey = no_WrapKey,
    .C_UnwrapKey = no_UnwrapKey,
    .C_DeriveKey = no_DeriveKey,
    .C_SeedRandom = no_SeedRandom,
    .C_GenerateRandom = no_GenerateRandom,
    .C_GetFunctionStatus = no_GetFunctionStatus,
    .C_CancelFunction = no_CancelFunction,
    .C_WaitForSlotEvent = no_WaitForSlotEvent,
};

CK_RV C_GetFunctionList(CK_FUNCTION_LIST_PTR_PTR list)
{
    if (list == NULL) {
        return CKR_ARGUMENTS_BAD;
    }
    *list = &functions;
    return CKR_OK;
}
