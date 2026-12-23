/*
 * What iotc-update (iotc_update.c) decides, without the system around it:
 * the requests it takes, the record it keeps, what a start means for an
 * update under way, and what RAUC said (docs/api-design.md, section 38).
 */
#ifndef UPDATE_RULES_H
#define UPDATE_RULES_H

#include <stdbool.h>
#include <stddef.h>

#define UPD_NAME_MAX 32U
#define UPD_TEXT_MAX 192U   /* a record, a request or a reply */

typedef enum {
    UPD_NONE,
    UPD_INSTALLING,
    UPD_RESTART,      /* written and switched to: the restart is next */
    UPD_TRIAL,        /* it runs, and hasn't shown yet that it works */
    UPD_INSTALLED,
    UPD_WENT_BACK,
    UPD_REFUSED,      /* the signature, the model or the version */
    UPD_FAILED        /* not reached or not written: worth another order */
} upd_state_t;

typedef struct {
    upd_state_t state;
    char id[UPD_NAME_MAX + 1U];
    char version[UPD_NAME_MAX + 1U];
    char slot;                /* 'A' or 'B': where it is written; '-' */
    bool old_changed;         /* the system it was ordered on isn't as installed */
    char boot[37];            /* the start of the system that wrote this record */
} upd_record_t;

typedef enum { UPD_ASK_BAD, UPD_ASK_STATUS, UPD_ASK_WORKS, UPD_ASK_INSTALL } upd_ask_t;

/* 1 to 32 characters of [A-Za-z0-9._-], without "..": it becomes part of an
 * address, and an argument of RAUC. The first is no '-' or '.'. */
bool upd_version_ok(const char *s, size_t len);

const char *upd_state_name(upd_state_t s);

/* A request: "status", "works" or "install ID VERSION". */
upd_ask_t upd_request(const char *text, size_t len, char *id, char *version);

/* The record as one line: "STATE ID VERSION SLOT CHANGED BOOT". The reply to
 * "status" is the same line. Reading takes nothing but such a line. */
size_t upd_record_write(const upd_record_t *r, char *text, size_t cap);
bool upd_record_read(upd_record_t *r, const char *text, size_t len);

/* At a start of iotc-update, in system `slot`, the start `boot`: what became
 * of the update. true if the record changed. */
bool upd_at_start(upd_record_t *r, char slot, const char *boot);

/* "1.10.0" is after "1.9.3": numbers, part by part. What follows them, such as
 * "-rc1", isn't compared. */
int upd_version_cmp(const char *a, const char *b);

/* A key's value in an INI file, as RAUC's settings and status are. */
bool upd_ini_get(const char *text, const char *section, const char *key, char *out, size_t cap);

/* The boot loader's state, a GRUB environment block. While `slot` runs it is
 * usable if it is whole, has an order, and lets that system start. If not,
 * upd_boot_state_new() writes one in which only the running system may start:
 * nobody knows what the other one is. On trial, the other is the way back. */
#define UPD_BOOT_STATE_LEN 1024U
bool upd_boot_state_ok(const char *state, size_t len, char slot);
void upd_boot_state_new(char *state, char slot, bool trial);

/* What a failed `rauc install` said: UPD_REFUSED if the bundle was turned
 * down, or else UPD_FAILED. */
upd_state_t upd_why(const char *said);

#endif /* UPDATE_RULES_H */
