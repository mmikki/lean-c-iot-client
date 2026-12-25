/*
 * A watch on the token (ID-3, ID-4): the PKCS#11 library's function list,
 * wrapped so a test sees how the client uses it. Calls that would change
 * the token or export a key are counted and refused; reads of a private
 * or secret key's value are counted. The fake PAL wraps the list with
 * p11_watch_wrap() when its pkcs11_wrap is set.
 */
#ifndef P11_WATCH_H
#define P11_WATCH_H

typedef struct {
    unsigned long session_flags;    /* every C_OpenSession()'s flags, ORed */
    unsigned int sessions;
    unsigned int logins;
    unsigned int logins_not_user;   /* as the security officer, or another user */
    unsigned int writes;            /* create, copy, destroy, set, generate, wrap, unwrap, derive, PINs, init */
    unsigned int secret_reads;      /* a private or secret key's value, or its parts */
    unsigned int signs;
} p11_watch_t;

extern p11_watch_t p11_watch;

/* If set, called at each signature, before it is made. */
extern void (*p11_watch_on_sign)(void);

/* CKF_RW_SESSION, without pkcs11.h. */
#define CKF_RW_SESSION_FLAG 0x2UL

/* The watched list, in place of the library's. Resets p11_watch. */
void *p11_watch_wrap(void *functions);

#endif /* P11_WATCH_H */
