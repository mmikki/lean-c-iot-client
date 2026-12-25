/* A watch on the token's PKCS#11 calls (p11_watch.h). */
#include "p11_watch.h"

#include <stdbool.h>
#include <string.h>

#include <p11-kit/pkcs11.h>

p11_watch_t p11_watch;
void (*p11_watch_on_sign)(void);

static CK_FUNCTION_LIST *real;
static CK_FUNCTION_LIST watched;

static CK_RV open_session(CK_SLOT_ID slot, CK_FLAGS flags, void *app, CK_NOTIFY notify, CK_SESSION_HANDLE *session)
{
    p11_watch.session_flags |= flags;
    p11_watch.sessions++;
    return real->C_OpenSession(slot, flags, app, notify, session);
}

static CK_RV login(CK_SESSION_HANDLE session, CK_USER_TYPE user, CK_UTF8CHAR *pin, CK_ULONG len)
{
    p11_watch.logins++;
    if (user != CKU_USER) {
        p11_watch.logins_not_user++;
    }
    return real->C_Login(session, user, pin, len);
}

static bool is_secret_part(CK_ATTRIBUTE_TYPE t)
{
    return t == CKA_VALUE || t == CKA_PRIVATE_EXPONENT || t == CKA_PRIME_1 || t == CKA_PRIME_2 ||
           t == CKA_EXPONENT_1 || t == CKA_EXPONENT_2 || t == CKA_COEFFICIENT;
}

static CK_RV get_attribute_value(CK_SESSION_HANDLE session, CK_OBJECT_HANDLE object, CK_ATTRIBUTE *tmpl,
                                 CK_ULONG count)
{
    for (CK_ULONG i = 0; i < count; i++) {
        CK_OBJECT_CLASS cls = (CK_OBJECT_CLASS)-1;
        CK_ATTRIBUTE get = { CKA_CLASS, &cls, sizeof(cls) };

        if (is_secret_part(tmpl[i].type) && real->C_GetAttributeValue(session, object, &get, 1) == CKR_OK &&
            (cls == CKO_PRIVATE_KEY || cls == CKO_SECRET_KEY)) {
            p11_watch.secret_reads++;
        }
    }
    return real->C_GetAttributeValue(session, object, tmpl, count);
}

static CK_RV sign(CK_SESSION_HANDLE session, CK_BYTE *data, CK_ULONG len, CK_BYTE *sig, CK_ULONG *sig_len)
{
    if (sig != NULL) {
        p11_watch.signs++;   /* not the call that asks for the size */
        if (p11_watch_on_sign != NULL) {
            p11_watch_on_sign();
        }
    }
    return real->C_Sign(session, data, len, sig, sig_len);
}

/* --- What changes the token or exports a key: counted and refused ------------------ */

static CK_RV written(void)
{
    p11_watch.writes++;
    return CKR_ACTION_PROHIBITED;
}

static CK_RV init_token(CK_SLOT_ID a, CK_UTF8CHAR *b, CK_ULONG c, CK_UTF8CHAR *d)
{
    (void)a; (void)b; (void)c; (void)d;
    return written();
}

static CK_RV init_pin(CK_SESSION_HANDLE a, CK_UTF8CHAR *b, CK_ULONG c)
{
    (void)a; (void)b; (void)c;
    return written();
}

static CK_RV set_pin(CK_SESSION_HANDLE a, CK_UTF8CHAR *b, CK_ULONG c, CK_UTF8CHAR *d, CK_ULONG e)
{
    (void)a; (void)b; (void)c; (void)d; (void)e;
    return written();
}

static CK_RV create_object(CK_SESSION_HANDLE a, CK_ATTRIBUTE *b, CK_ULONG c, CK_OBJECT_HANDLE *d)
{
    (void)a; (void)b; (void)c; (void)d;
    return written();
}

static CK_RV copy_object(CK_SESSION_HANDLE a, CK_OBJECT_HANDLE b, CK_ATTRIBUTE *c, CK_ULONG d, CK_OBJECT_HANDLE *e)
{
    (void)a; (void)b; (void)c; (void)d; (void)e;
    return written();
}

static CK_RV destroy_object(CK_SESSION_HANDLE a, CK_OBJECT_HANDLE b)
{
    (void)a; (void)b;
    return written();
}

static CK_RV set_attribute_value(CK_SESSION_HANDLE a, CK_OBJECT_HANDLE b, CK_ATTRIBUTE *c, CK_ULONG d)
{
    (void)a; (void)b; (void)c; (void)d;
    return written();
}

static CK_RV generate_key(CK_SESSION_HANDLE a, CK_MECHANISM *b, CK_ATTRIBUTE *c, CK_ULONG d, CK_OBJECT_HANDLE *e)
{
    (void)a; (void)b; (void)c; (void)d; (void)e;
    return written();
}

static CK_RV generate_key_pair(CK_SESSION_HANDLE a, CK_MECHANISM *b, CK_ATTRIBUTE *c, CK_ULONG d, CK_ATTRIBUTE *e,
                               CK_ULONG f, CK_OBJECT_HANDLE *g, CK_OBJECT_HANDLE *h)
{
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h;
    return written();
}

static CK_RV wrap_key(CK_SESSION_HANDLE a, CK_MECHANISM *b, CK_OBJECT_HANDLE c, CK_OBJECT_HANDLE d, CK_BYTE *e,
                      CK_ULONG *f)
{
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    return written();
}

static CK_RV unwrap_key(CK_SESSION_HANDLE a, CK_MECHANISM *b, CK_OBJECT_HANDLE c, CK_BYTE *d, CK_ULONG e,
                        CK_ATTRIBUTE *f, CK_ULONG g, CK_OBJECT_HANDLE *h)
{
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h;
    return written();
}

static CK_RV derive_key(CK_SESSION_HANDLE a, CK_MECHANISM *b, CK_OBJECT_HANDLE c, CK_ATTRIBUTE *d, CK_ULONG e,
                        CK_OBJECT_HANDLE *f)
{
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    return written();
}

void *p11_watch_wrap(void *functions)
{
    real = functions;
    watched = *real;
    memset(&p11_watch, 0, sizeof(p11_watch));
    watched.C_OpenSession = open_session;
    watched.C_Login = login;
    watched.C_GetAttributeValue = get_attribute_value;
    watched.C_Sign = sign;
    watched.C_InitToken = init_token;
    watched.C_InitPIN = init_pin;
    watched.C_SetPIN = set_pin;
    watched.C_CreateObject = create_object;
    watched.C_CopyObject = copy_object;
    watched.C_DestroyObject = destroy_object;
    watched.C_SetAttributeValue = set_attribute_value;
    watched.C_GenerateKey = generate_key;
    watched.C_GenerateKeyPair = generate_key_pair;
    watched.C_WrapKey = wrap_key;
    watched.C_UnwrapKey = unwrap_key;
    watched.C_DeriveKey = derive_key;
    return &watched;
}
