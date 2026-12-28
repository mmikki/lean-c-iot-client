/*
 * The PKCS#11 software token on PSA (iotc_token.h). One caller at a time:
 * the client's task opens it and signs with it.
 */
#include <string.h>

#include <psa/crypto.h>

#include "token_private.h"

#define SESSIONS 4
#define OBJECTS (1 + IOTC_TOKEN_CERTS)       /* the key, then the certificates */
#define HANDLE(slot, obj) ((CK_OBJECT_HANDLE)((slot) * 16U + (obj) + 1U))

typedef struct {
    const uint8_t *label;
    size_t label_len;
    const uint8_t *value;
    size_t len;
} object_t;

typedef struct {
    const uint8_t *label;
    size_t label_len;
    const uint8_t *pin;                       /* NULL: no login */
    size_t pin_len;
    object_t objects[OBJECTS];                /* [0] the key: its value is the scalar */
    unsigned int n_objects;
    bool logged_in;
    psa_key_id_t key;                         /* from the first signing; 0 before */
} slot_t;

typedef struct {
    bool open;
    unsigned int slot;
    CK_OBJECT_HANDLE found[OBJECTS];
    unsigned int n_found;
    bool finding;
    bool signing;
} session_t;

static slot_t slots[IOTC_TOKEN_SLOTS];
static unsigned int n_slots;
static session_t sessions[SESSIONS];
static bool initialized;

/* --- The areas ------------------------------------------------------------------ */

/* An object's item: a label's length, the label, the value. */
static bool object(const uint8_t *v, size_t len, object_t *o)
{
    if (len < 1U || (size_t)v[0] + 1U > len) {
        return false;
    }
    o->label = v + 1;
    o->label_len = v[0];
    o->value = v + 1 + v[0];
    o->len = len - 1U - v[0];
    return o->label_len != 0U && o->len != 0U;
}

bool iotc_token_add(const uint8_t *base, size_t size)
{
    slot_t s;
    area_t a;
    size_t at = 4;
    uint16_t tag;
    const uint8_t *v;
    size_t len;

    if (n_slots == IOTC_TOKEN_SLOTS || !area_open(&a, base, size, AREA_TOKEN_MAGIC)) {
        return false;
    }
    memset(&s, 0, sizeof(s));
    s.n_objects = 1;
    while (area_next(&a, &at, &tag, &v, &len)) {
        if (tag == TOKEN_LABEL && len <= 32U) {
            s.label = v;
            s.label_len = len;
        } else if (tag == TOKEN_PIN) {
            s.pin = v;
            s.pin_len = len;
        } else if (tag == TOKEN_KEY && s.objects[0].value == NULL) {
            if (!object(v, len, &s.objects[0]) || (s.objects[0].len != 32U && s.objects[0].len != 48U)) {
                return false;
            }
        } else if (tag == TOKEN_CERT && s.n_objects < OBJECTS) {
            if (!object(v, len, &s.objects[s.n_objects++])) {
                return false;
            }
        } else {
            return false;   /* a factory's mistake: say so at once */
        }
    }
    if (s.label == NULL || s.objects[0].value == NULL) {
        return false;
    }
    slots[n_slots++] = s;
    return true;
}

#if defined(IOTC_TOKEN_FILES)
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>

/* Test only: one slot for each file in $IOTC_TOKEN_AREAS, a directory,
 * read once and kept while the library is loaded. */
static uint8_t *files[IOTC_TOKEN_SLOTS];
static unsigned int n_files;

/* When a test unloads the library, what it read goes with it. */
__attribute__((destructor)) static void drop_files(void)
{
    while (n_files > 0U) {
        free(files[--n_files]);
    }
}

static void add_files(void)
{
    const char *dir = getenv("IOTC_TOKEN_AREAS");
    DIR *d = dir != NULL ? opendir(dir) : NULL;
    const struct dirent *e;
    char path[512];

    while (d != NULL && (e = readdir(d)) != NULL) {
        FILE *fp;
        uint8_t *buf = NULL;
        long size;

        if (e->d_name[0] == '.' || (size_t)snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= sizeof(path) ||
            (fp = fopen(path, "rb")) == NULL) {
            continue;
        }
        if (fseek(fp, 0, SEEK_END) == 0 && (size = ftell(fp)) > 0 && fseek(fp, 0, SEEK_SET) == 0) {
            buf = malloc((size_t)size);
            if (buf != NULL && (fread(buf, 1, (size_t)size, fp) != (size_t)size || !iotc_token_add(buf, (size_t)size))) {
                free(buf);
            } else if (buf != NULL) {
                files[n_files++] = buf;   /* a slot each: at most IOTC_TOKEN_SLOTS */
            }
        }
        (void)fclose(fp);
    }
    if (d != NULL) {
        (void)closedir(d);
    }
}

psa_key_id_t iotc_token_key_of(CK_SLOT_ID slot)
{
    return slot < n_slots ? slots[slot].key : 0U;
}
#endif

/* --- Helpers ---------------------------------------------------------------------- */

static void pad(unsigned char *out, size_t size, const void *s, size_t len)
{
    memset(out, ' ', size);
    memcpy(out, s, len < size ? len : size);
}

static session_t *session_of(CK_SESSION_HANDLE h)
{
    return initialized && h >= 1U && h <= SESSIONS && sessions[h - 1U].open ? &sessions[h - 1U] : NULL;
}

/* Whether the session may see the object: the key only after the login,
 * where the token has a PIN, as PKCS#11's private objects. */
static bool visible(const slot_t *s, unsigned int obj)
{
    return obj < s->n_objects && (obj != 0U || s->pin == NULL || s->logged_in);
}

/* The object's attribute. */
static CK_RV value_of(const slot_t *s, unsigned int obj, CK_ATTRIBUTE_TYPE type, const void **v, CK_ULONG *len)
{
    static const CK_OBJECT_CLASS key_class = CKO_PRIVATE_KEY;
    static const CK_OBJECT_CLASS cert_class = CKO_CERTIFICATE;
    static const CK_KEY_TYPE ec = CKK_EC;
    static const CK_CERTIFICATE_TYPE x509 = CKC_X_509;
    static const CK_BBOOL yes = CK_TRUE;
    static const CK_BBOOL no = CK_FALSE;
    const object_t *o = &s->objects[obj];
    bool key = obj == 0U;

    *len = sizeof(CK_BBOOL);
    switch (type) {
    case CKA_CLASS:
        *v = key ? &key_class : &cert_class;
        *len = sizeof(CK_OBJECT_CLASS);
        return CKR_OK;
    case CKA_LABEL:
        *v = o->label;
        *len = o->label_len;
        return CKR_OK;
    case CKA_TOKEN:
        *v = &yes;
        return CKR_OK;
    case CKA_PRIVATE:
    case CKA_MODIFIABLE:
        *v = key && type == CKA_PRIVATE ? &yes : &no;
        return CKR_OK;
    case CKA_VALUE:
        if (key) {
            return CKR_ATTRIBUTE_SENSITIVE;   /* ID-3 */
        }
        *v = o->value;
        *len = o->len;
        return CKR_OK;
    default:
        break;
    }
    if (key) {
        switch (type) {
        case CKA_KEY_TYPE:
            *v = &ec;
            *len = sizeof(ec);
            return CKR_OK;
        case CKA_SIGN:
        case CKA_SENSITIVE:
        case CKA_ALWAYS_SENSITIVE:
        case CKA_NEVER_EXTRACTABLE:
            *v = &yes;
            return CKR_OK;
        case CKA_EXTRACTABLE:
        case CKA_DECRYPT:
        case CKA_DERIVE:
        case CKA_UNWRAP:
            *v = &no;
            return CKR_OK;
        default:
            break;
        }
    } else if (type == CKA_CERTIFICATE_TYPE) {
        *v = &x509;
        *len = sizeof(x509);
        return CKR_OK;
    }
    return CKR_ATTRIBUTE_TYPE_INVALID;
}

/* --- General ------------------------------------------------------------------------ */

CK_RV iotc_tok_Initialize(void *init_args)
{
    (void)init_args;   /* one caller: no locking to agree on */
    if (initialized) {
        return CKR_CRYPTOKI_ALREADY_INITIALIZED;
    }
#if defined(IOTC_TOKEN_FILES)
    if (n_slots == 0U) {
        add_files();
    }
#endif
    if (psa_crypto_init() != PSA_SUCCESS) {
        return CKR_GENERAL_ERROR;
    }
    initialized = true;
    return CKR_OK;
}

/* The signatures below are PKCS#11's, with pointers that it doesn't make
 * const. */
// cppcheck-suppress constParameterPointer
CK_RV iotc_tok_Finalize(void *reserved)
{
    if (!initialized) {
        return CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    if (reserved != NULL) {
        return CKR_ARGUMENTS_BAD;
    }
    for (unsigned int i = 0; i < n_slots; i++) {
        if (slots[i].key != 0U) {
            (void)psa_destroy_key(slots[i].key);
            slots[i].key = 0;
        }
        slots[i].logged_in = false;
    }
    memset(sessions, 0, sizeof(sessions));
    initialized = false;
    return CKR_OK;
}

CK_RV iotc_tok_GetInfo(CK_INFO *info)
{
    if (!initialized) {
        return CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    memset(info, 0, sizeof(*info));
    info->cryptokiVersion.major = 2;
    info->cryptokiVersion.minor = 40;
    pad(info->manufacturerID, sizeof(info->manufacturerID), "lean-c-iot-client", 17);
    pad(info->libraryDescription, sizeof(info->libraryDescription), "software token on PSA", 21);
    info->libraryVersion.major = 1;
    return CKR_OK;
}

/* --- Slots and tokens ---------------------------------------------------------------- */

CK_RV iotc_tok_GetSlotList(unsigned char token_present, CK_SLOT_ID *slot_list, unsigned long *count)
{
    (void)token_present;   /* each slot has its token */
    if (!initialized) {
        return CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    if (slot_list != NULL) {
        if (*count < n_slots) {
            *count = n_slots;
            return CKR_BUFFER_TOO_SMALL;
        }
        for (unsigned int i = 0; i < n_slots; i++) {
            slot_list[i] = i;
        }
    }
    *count = n_slots;
    return CKR_OK;
}

CK_RV iotc_tok_GetSlotInfo(CK_SLOT_ID slot_id, CK_SLOT_INFO *info)
{
    if (!initialized) {
        return CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    if (slot_id >= n_slots) {
        return CKR_SLOT_ID_INVALID;
    }
    memset(info, 0, sizeof(*info));
    pad(info->slotDescription, sizeof(info->slotDescription), "provisioning area", 17);
    pad(info->manufacturerID, sizeof(info->manufacturerID), "lean-c-iot-client", 17);
    info->flags = CKF_TOKEN_PRESENT;
    return CKR_OK;
}

CK_RV iotc_tok_GetTokenInfo(CK_SLOT_ID slot_id, CK_TOKEN_INFO *info)
{
    const slot_t *s;

    if (!initialized) {
        return CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    if (slot_id >= n_slots) {
        return CKR_SLOT_ID_INVALID;
    }
    s = &slots[slot_id];
    memset(info, 0, sizeof(*info));
    pad(info->label, sizeof(info->label), s->label, s->label_len);
    pad(info->manufacturerID, sizeof(info->manufacturerID), "lean-c-iot-client", 17);
    pad(info->model, sizeof(info->model), "iotc-token", 10);
    pad(info->serialNumber, sizeof(info->serialNumber), "0", 1);
    pad(info->utcTime, sizeof(info->utcTime), "", 0);
    info->flags = CKF_TOKEN_INITIALIZED | CKF_WRITE_PROTECTED |
                  (s->pin != NULL ? CKF_LOGIN_REQUIRED | CKF_USER_PIN_INITIALIZED : 0U);
    info->ulMaxSessionCount = SESSIONS;
    for (unsigned int i = 0; i < SESSIONS; i++) {
        info->ulSessionCount += sessions[i].open && sessions[i].slot == slot_id ? 1U : 0U;
    }
    info->ulMaxPinLen = 64;
    info->ulTotalPublicMemory = CK_UNAVAILABLE_INFORMATION;
    info->ulFreePublicMemory = CK_UNAVAILABLE_INFORMATION;
    info->ulTotalPrivateMemory = CK_UNAVAILABLE_INFORMATION;
    info->ulFreePrivateMemory = CK_UNAVAILABLE_INFORMATION;
    return CKR_OK;
}

/* --- Sessions and the login ------------------------------------------------------------ */

CK_RV iotc_tok_OpenSession(CK_SLOT_ID slot_id, CK_FLAGS flags, void *application, CK_NOTIFY notify,
                           CK_SESSION_HANDLE *session)
{
    (void)application;
    (void)notify;
    if (!initialized) {
        return CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    if (slot_id >= n_slots) {
        return CKR_SLOT_ID_INVALID;
    }
    if ((flags & CKF_SERIAL_SESSION) == 0U) {
        return CKR_SESSION_PARALLEL_NOT_SUPPORTED;
    }
    if ((flags & CKF_RW_SESSION) != 0U) {
        return CKR_TOKEN_WRITE_PROTECTED;   /* ID-4 */
    }
    for (unsigned int i = 0; i < SESSIONS; i++) {
        if (!sessions[i].open) {
            memset(&sessions[i], 0, sizeof(sessions[i]));
            sessions[i].open = true;
            sessions[i].slot = (unsigned int)slot_id;
            *session = (CK_SESSION_HANDLE)i + 1U;
            return CKR_OK;
        }
    }
    return CKR_SESSION_COUNT;
}

CK_RV iotc_tok_CloseSession(CK_SESSION_HANDLE session)
{
    session_t *se = session_of(session);
    bool last = true;

    if (se == NULL) {
        return initialized ? CKR_SESSION_HANDLE_INVALID : CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    se->open = false;
    for (unsigned int i = 0; i < SESSIONS; i++) {
        last = last && !(sessions[i].open && sessions[i].slot == se->slot);
    }
    if (last) {
        slots[se->slot].logged_in = false;   /* the login ends with the token's last session */
    }
    return CKR_OK;
}

CK_RV iotc_tok_CloseAllSessions(CK_SLOT_ID slot_id)
{
    if (!initialized) {
        return CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    if (slot_id >= n_slots) {
        return CKR_SLOT_ID_INVALID;
    }
    for (unsigned int i = 0; i < SESSIONS; i++) {
        if (sessions[i].slot == slot_id) {
            sessions[i].open = false;
        }
    }
    slots[slot_id].logged_in = false;
    return CKR_OK;
}

CK_RV iotc_tok_GetSessionInfo(CK_SESSION_HANDLE session, CK_SESSION_INFO *info)
{
    const session_t *se = session_of(session);

    if (se == NULL) {
        return initialized ? CKR_SESSION_HANDLE_INVALID : CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    memset(info, 0, sizeof(*info));
    info->slotID = se->slot;
    info->state = slots[se->slot].logged_in ? CKS_RO_USER_FUNCTIONS : CKS_RO_PUBLIC_SESSION;
    info->flags = CKF_SERIAL_SESSION;
    return CKR_OK;
}

CK_RV iotc_tok_Login(CK_SESSION_HANDLE session, CK_USER_TYPE user_type, unsigned char *pin,
                     unsigned long pin_len)
{
    const session_t *se = session_of(session);
    slot_t *s;
    unsigned char diff = 0;

    if (se == NULL) {
        return initialized ? CKR_SESSION_HANDLE_INVALID : CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    s = &slots[se->slot];
    if (user_type != CKU_USER) {
        return CKR_USER_TYPE_INVALID;   /* no security officer: nothing to administer */
    }
    if (s->logged_in) {
        return CKR_USER_ALREADY_LOGGED_IN;
    }
    if (s->pin == NULL) {
        return CKR_OK;
    }
    if (pin == NULL) {
        return CKR_ARGUMENTS_BAD;
    }
    /* In time that doesn't depend on where the PIN differs. */
    for (size_t i = 0; i < s->pin_len; i++) {
        diff |= (unsigned char)(s->pin[i] ^ (i < pin_len ? pin[i] : 0U));
    }
    if (diff != 0U || pin_len != s->pin_len) {
        return CKR_PIN_INCORRECT;
    }
    s->logged_in = true;
    return CKR_OK;
}

CK_RV iotc_tok_Logout(CK_SESSION_HANDLE session)
{
    const session_t *se = session_of(session);

    if (se == NULL) {
        return initialized ? CKR_SESSION_HANDLE_INVALID : CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    if (!slots[se->slot].logged_in) {
        return CKR_USER_NOT_LOGGED_IN;
    }
    slots[se->slot].logged_in = false;
    return CKR_OK;
}

/* --- Objects ---------------------------------------------------------------------------- */

CK_RV iotc_tok_GetAttributeValue(CK_SESSION_HANDLE session, CK_OBJECT_HANDLE object, CK_ATTRIBUTE *templ,
                                 unsigned long count)
{
    const session_t *se = session_of(session);
    unsigned int obj;
    CK_RV result = CKR_OK;

    if (se == NULL) {
        return initialized ? CKR_SESSION_HANDLE_INVALID : CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    obj = (unsigned int)(object - HANDLE(se->slot, 0));
    if (object < HANDLE(se->slot, 0) || !visible(&slots[se->slot], obj)) {
        return CKR_OBJECT_HANDLE_INVALID;
    }
    /* Every attribute, each with its own outcome; the call's is the last
     * failure (PKCS#11, C_GetAttributeValue). */
    for (unsigned long i = 0; i < count; i++) {
        const void *v = NULL;
        CK_ULONG len = 0;
        CK_RV rv = value_of(&slots[se->slot], obj, templ[i].type, &v, &len);

        if (rv != CKR_OK) {
            templ[i].ulValueLen = CK_UNAVAILABLE_INFORMATION;
            result = rv;
        } else if (templ[i].pValue == NULL) {
            templ[i].ulValueLen = len;
        } else if (templ[i].ulValueLen < len) {
            templ[i].ulValueLen = CK_UNAVAILABLE_INFORMATION;
            result = CKR_BUFFER_TOO_SMALL;
        } else {
            memcpy(templ[i].pValue, v, len);
            templ[i].ulValueLen = len;
        }
    }
    return result;
}

CK_RV iotc_tok_FindObjectsInit(CK_SESSION_HANDLE session, CK_ATTRIBUTE *templ, unsigned long count)
{
    session_t *se = session_of(session);
    const slot_t *s;

    if (se == NULL) {
        return initialized ? CKR_SESSION_HANDLE_INVALID : CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    if (se->finding) {
        return CKR_OPERATION_ACTIVE;
    }
    s = &slots[se->slot];
    se->n_found = 0;
    for (unsigned int obj = 0; obj < s->n_objects; obj++) {
        bool match = visible(s, obj);

        for (unsigned long i = 0; match && i < count; i++) {
            const void *v;
            CK_ULONG len;

            match = value_of(s, obj, templ[i].type, &v, &len) == CKR_OK && len == templ[i].ulValueLen &&
                    (len == 0U || memcmp(v, templ[i].pValue, len) == 0);
        }
        if (match) {
            se->found[se->n_found++] = HANDLE(se->slot, obj);
        }
    }
    se->finding = true;
    return CKR_OK;
}

CK_RV iotc_tok_FindObjects(CK_SESSION_HANDLE session, CK_OBJECT_HANDLE *object, unsigned long max_object_count,
                           unsigned long *object_count)
{
    session_t *se = session_of(session);
    unsigned long n = 0;

    if (se == NULL) {
        return initialized ? CKR_SESSION_HANDLE_INVALID : CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    if (!se->finding) {
        return CKR_OPERATION_NOT_INITIALIZED;
    }
    while (n < max_object_count && se->n_found > 0U) {
        object[n++] = se->found[0];
        memmove(se->found, se->found + 1, --se->n_found * sizeof(se->found[0]));
    }
    *object_count = n;
    return CKR_OK;
}

CK_RV iotc_tok_FindObjectsFinal(CK_SESSION_HANDLE session)
{
    session_t *se = session_of(session);

    if (se == NULL) {
        return initialized ? CKR_SESSION_HANDLE_INVALID : CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    if (!se->finding) {
        return CKR_OPERATION_NOT_INITIALIZED;
    }
    se->finding = false;
    return CKR_OK;
}

/* --- Signing ------------------------------------------------------------------------------ */

/* The key as PSA's: it signs, and can't be exported (ID-3). */
static CK_RV import_key(slot_t *s)
{
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_status_t st;

    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, s->objects[0].len * 8U);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_HASH);
    psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));
    st = psa_import_key(&a, s->objects[0].value, s->objects[0].len, &s->key);
    psa_reset_key_attributes(&a);
    if (st != PSA_SUCCESS) {
        s->key = 0;
        return st == PSA_ERROR_NOT_SUPPORTED ? CKR_KEY_TYPE_INCONSISTENT : CKR_DEVICE_ERROR;
    }
    return CKR_OK;
}

// cppcheck-suppress constParameterPointer
CK_RV iotc_tok_SignInit(CK_SESSION_HANDLE session, CK_MECHANISM *mechanism, CK_OBJECT_HANDLE key)
{
    session_t *se = session_of(session);
    slot_t *s;

    if (se == NULL) {
        return initialized ? CKR_SESSION_HANDLE_INVALID : CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    s = &slots[se->slot];
    if (se->signing) {
        return CKR_OPERATION_ACTIVE;
    }
    if (mechanism == NULL || mechanism->mechanism != CKM_ECDSA) {
        return CKR_MECHANISM_INVALID;
    }
    if (s->pin != NULL && !s->logged_in) {
        return CKR_USER_NOT_LOGGED_IN;
    }
    if (key != HANDLE(se->slot, 0)) {
        return CKR_KEY_HANDLE_INVALID;
    }
    if (s->key == 0U) {
        CK_RV rv = import_key(s);

        if (rv != CKR_OK) {
            return rv;
        }
    }
    se->signing = true;
    return CKR_OK;
}

// cppcheck-suppress constParameterPointer
CK_RV iotc_tok_Sign(CK_SESSION_HANDLE session, unsigned char *data, unsigned long data_len,
                    unsigned char *signature, unsigned long *signature_len)
{
    session_t *se = session_of(session);
    psa_algorithm_t alg;
    size_t size;
    size_t out = 0;
    psa_status_t st;

    if (se == NULL) {
        return initialized ? CKR_SESSION_HANDLE_INVALID : CKR_CRYPTOKI_NOT_INITIALIZED;
    }
    if (!se->signing) {
        return CKR_OPERATION_NOT_INITIALIZED;
    }
    size = 2U * slots[se->slot].objects[0].len;   /* r and s */
    if (signature == NULL) {
        *signature_len = size;   /* the size: the operation goes on */
        return CKR_OK;
    }
    if (*signature_len < size) {
        *signature_len = size;
        return CKR_BUFFER_TOO_SMALL;
    }
    se->signing = false;
    if (data_len == 32U) {
        alg = PSA_ALG_ECDSA(PSA_ALG_SHA_256);
#if defined(PSA_WANT_ALG_SHA_384)
    } else if (data_len == 48U) {
        alg = PSA_ALG_ECDSA(PSA_ALG_SHA_384);
#endif
    } else {
        return CKR_DATA_LEN_RANGE;
    }
    st = psa_sign_hash(slots[se->slot].key, alg, data, data_len, signature, *signature_len, &out);
    if (st != PSA_SUCCESS) {
        return CKR_DEVICE_ERROR;
    }
    *signature_len = out;
    return CKR_OK;
}
