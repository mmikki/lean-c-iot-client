/*
 * iotc-ref's side of a signed update (docs/api-design.md, section 38): it asks
 * iotc-update (iotc_update.c), over its local socket. One request at a time,
 * and never a wait: the main loop calls ref_update_poll(). iotc-ref has no
 * right to install or to restart the system itself.
 */
#ifndef REF_UPDATE_H
#define REF_UPDATE_H

#include <stdbool.h>
#include <stdint.h>

#include "update_rules.h"

typedef enum {
    REF_UPD_NOTHING,
    REF_UPD_TAKEN,      /* the order: iotc-update has it, or had it before */
    REF_UPD_NOT_TAKEN,  /* one is under way, or the version isn't one */
    REF_UPD_CHANGED     /* rec */
} ref_upd_event_t;

typedef struct {
    const char *path;             /* NULL: this device takes no updates */
    int fd;                       /* the request under way; -1 */
    uint32_t next, give_up;
    char order[UPD_TEXT_MAX];     /* to send: "install ..." */
    char sent;                    /* 's', 'w' or 'i' */
    bool works;                   /* to say */
    bool said;                    /* and said, since the last word on the update */
    bool watch;                   /* something is under way: ask again */
    upd_record_t rec;             /* the last update, as iotc-update said */
} ref_update_t;

/* path: iotc-update's socket, or NULL. Waits for its first word, for at most
 * 3 s, for the first registration. */
void ref_update_open(ref_update_t *u, const char *path, uint32_t (*now_ms)(void *ctx), void *ctx);

void ref_update_install(ref_update_t *u, const char *id, const char *version);

/* The system on trial can be updated again. */
void ref_update_works(ref_update_t *u);

/* From the main loop. *next: when to call it again, if sooner. */
ref_upd_event_t ref_update_poll(ref_update_t *u, uint32_t now, uint32_t *next);

#endif /* REF_UPDATE_H */
