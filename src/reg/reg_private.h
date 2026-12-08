/*
 * The registration module's internal functions, shared between its files.
 */
#ifndef IOTC_REG_PRIVATE_H
#define IOTC_REG_PRIVATE_H

#include "iotc/iotc_reg.h"

/* The client's own domains (CFG-8), first in the config section. */
#define IOTC_REG_OWN_DOMAINS 2
extern const char *const iotc_reg_own_domains[IOTC_REG_OWN_DOMAINS];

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

#endif /* IOTC_REG_PRIVATE_H */
