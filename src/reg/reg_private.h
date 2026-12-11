/*
 * The registration module's internal functions, shared between its files.
 */
#ifndef IOTC_REG_PRIVATE_H
#define IOTC_REG_PRIVATE_H

#include "iotc/iotc_reg.h"

/* The client's own domains (CFG-8), debug and mqtt, first in the config
 * section. Their handlers take the module as their ctx. */
#define IOTC_REG_OWN_DOMAINS 2
extern const iotc_cfg_domain_t iotc_reg_own_domains[IOTC_REG_OWN_DOMAINS];

/* The domain at index i: the client's, then the application's. */
const iotc_cfg_domain_t *iotc_reg_domain(iotc_reg_t *r, size_t i, void **ctx);

/* A section's or a domain's name: ^[a-z][a-z0-9_]{0,31}$
 * (register.schema.json, common.schema.json). */
bool iotc_reg_name_ok(const char *name);

/* The members the registration always has: v, req, serial, client,
 * platform and config. With the application's, at most 16. */
bool iotc_reg_reserved(const char *name);
#define IOTC_REG_MEMBERS_MAX 16
#define IOTC_REG_OWN_MEMBERS 6

/* Write the registration into r->payload, with r->req (REG-9, REG-10).
 * IOTC_E_TOO_LARGE if it doesn't fit, or a section's own failure; then
 * *section names the section. */
iotc_status_t iotc_reg_write(iotc_reg_t *r, size_t *len, const char **section);

/* config.c: a domain on c2d/{serial}/config/{domain}, inside the
 * client's read (CFG-1, CFG-2); and the acknowledgements, sent from the
 * module's step. */
void iotc_reg_on_config(iotc_reg_t *r, const iotc_rx_msg_t *m);

/* A domain's message parsed, checked and applied, if its handler takes it:
 * IOTC_E_FORMAT if it has no version to answer with, else IOTC_OK and how
 * it went. index is the domain's, -1 for an unknown one. */
typedef struct {
    char version[IOTC_REG_VERSION_MAX + 1];
    iotc_cfg_result_t result;
    const char *reason;         /* refused: static */
    int index;
} iotc_reg_taken_t;
iotc_status_t iotc_reg_take(iotc_reg_t *r, const char *domain, const uint8_t *payload, size_t payload_len,
                            iotc_reg_taken_t *t);

/* store.c (CFG-6): keep domain i's message, if the domain is kept and the
 * PAL can; and, in iotc_reg_init(), apply each domain the PAL kept. */
void iotc_reg_keep(iotc_reg_t *r, size_t i, const uint8_t *msg, size_t len);
void iotc_reg_restore(iotc_reg_t *r);
void iotc_reg_send_acks(iotc_reg_t *r, uint32_t now);

/* A log event from the module (iotc_module.h's iotc_log()), in reg.c. */
void iotc_reg_ignored(iotc_reg_t *r, iotc_reg_why_t why);

#endif /* IOTC_REG_PRIVATE_H */
