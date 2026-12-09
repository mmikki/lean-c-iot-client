/*
 * Inside the token (iotc_token.h): the functions token.c implements, which
 * function_list.c lists.
 */
#ifndef IOTC_TOKEN_PRIVATE_H
#define IOTC_TOKEN_PRIVATE_H

#include "iotc_token.h"

CK_RV iotc_tok_Initialize(void *init_args);
CK_RV iotc_tok_Finalize(void *reserved);
CK_RV iotc_tok_GetInfo(CK_INFO *info);
CK_RV iotc_tok_GetSlotList(unsigned char token_present, CK_SLOT_ID *slot_list, unsigned long *count);
CK_RV iotc_tok_GetSlotInfo(CK_SLOT_ID slot_id, CK_SLOT_INFO *info);
CK_RV iotc_tok_GetTokenInfo(CK_SLOT_ID slot_id, CK_TOKEN_INFO *info);
CK_RV iotc_tok_OpenSession(CK_SLOT_ID slot_id, CK_FLAGS flags, void *application, CK_NOTIFY notify, CK_SESSION_HANDLE *session);
CK_RV iotc_tok_CloseSession(CK_SESSION_HANDLE session);
CK_RV iotc_tok_CloseAllSessions(CK_SLOT_ID slot_id);
CK_RV iotc_tok_GetSessionInfo(CK_SESSION_HANDLE session, CK_SESSION_INFO *info);
CK_RV iotc_tok_Login(CK_SESSION_HANDLE session, CK_USER_TYPE user_type, unsigned char *pin, unsigned long pin_len);
CK_RV iotc_tok_Logout(CK_SESSION_HANDLE session);
CK_RV iotc_tok_GetAttributeValue(CK_SESSION_HANDLE session, CK_OBJECT_HANDLE object, CK_ATTRIBUTE *templ, unsigned long count);
CK_RV iotc_tok_FindObjectsInit(CK_SESSION_HANDLE session, CK_ATTRIBUTE *templ, unsigned long count);
CK_RV iotc_tok_FindObjects(CK_SESSION_HANDLE session, CK_OBJECT_HANDLE *object, unsigned long max_object_count, unsigned long *object_count);
CK_RV iotc_tok_FindObjectsFinal(CK_SESSION_HANDLE session);
CK_RV iotc_tok_SignInit(CK_SESSION_HANDLE session, CK_MECHANISM *mechanism, CK_OBJECT_HANDLE key);
CK_RV iotc_tok_Sign(CK_SESSION_HANDLE session, unsigned char *data, unsigned long data_len, unsigned char *signature, unsigned long *signature_len);

#if defined(IOTC_TOKEN_FILES)
#include <psa/crypto.h>
/* Test only: the slot's PSA key, 0 before its first signing. */
psa_key_id_t iotc_token_key_of(CK_SLOT_ID slot);
#endif

#endif /* IOTC_TOKEN_PRIVATE_H */
