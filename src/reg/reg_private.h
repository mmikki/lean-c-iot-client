/*
 * The registration module's internal functions, shared between its files.
 */
#ifndef IOTC_REG_PRIVATE_H
#define IOTC_REG_PRIVATE_H

#include "iotc/iotc_reg.h"

/* A section's name: ^[a-z][a-z0-9_]{0,31}$ (register.schema.json). */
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

/* A log event from the module (iotc_module.h's iotc_log()), in reg.c. */
void iotc_reg_ignored(iotc_reg_t *r, iotc_reg_why_t why);

#endif /* IOTC_REG_PRIVATE_H */
