/*
 * The simple configuration model's internal functions, shared between its
 * files.
 */
#ifndef CFG_SIMPLE_PRIVATE_H
#define CFG_SIMPLE_PRIVATE_H

#include "iotc/iotc_cfg_simple.h"

/* The client's own domains (CFG-8), debug and mqtt, first in the config
 * section. Their handlers take the module as their ctx. */
#define CFG_SIMPLE_OWN_DOMAINS 2
extern const iotc_cfg_domain_t cfg_simple_own_domains[CFG_SIMPLE_OWN_DOMAINS];

/* The domain at index i: the client's, then the application's. */
const iotc_cfg_domain_t *cfg_simple_domain(iotc_cfg_simple_t *r, size_t i, void **ctx);

/* A domain's name: ^[a-z][a-z0-9_]{0,31}$ (common.schema.json). */
bool cfg_simple_name_ok(const char *name);

/* config.c: a domain on c2d/{serial}/config/{domain}, inside the
 * client's read (CFG-1, CFG-2); and the acknowledgements, sent from the
 * module's step. */
void cfg_simple_on_config(iotc_cfg_simple_t *r, const iotc_rx_msg_t *m);
void cfg_simple_send_acks(iotc_cfg_simple_t *r, uint32_t now);

/* A domain's message parsed, checked and applied, if its handler takes it:
 * IOTC_E_FORMAT if it has no version to answer with, else IOTC_OK and how
 * it went. index is the domain's, -1 for an unknown one. */
typedef struct {
    char version[IOTC_CFG_SIMPLE_VERSION_MAX + 1];
    iotc_cfg_result_t result;
    const char *reason;         /* refused: static */
    int index;
} cfg_simple_taken_t;
iotc_status_t cfg_simple_take(iotc_cfg_simple_t *r, const char *domain, const uint8_t *payload, size_t payload_len,
                              cfg_simple_taken_t *t);

/* store.c (CFG-6): keep domain i's message, if the domain is kept and the
 * PAL can; and, at init, apply each domain the PAL kept. */
void cfg_simple_keep(iotc_cfg_simple_t *r, size_t i, const uint8_t *msg, size_t len);
void cfg_simple_restore(iotc_cfg_simple_t *r);

/* A message the module drops: the registration module's log event,
 * reg.ignored, as before the models parted (the log contract). */
void cfg_simple_ignored(iotc_cfg_simple_t *r, iotc_reg_why_t why);

/* Whether the cloud may configure the device: the registration answered
 * stored or hold on this connection (REG-13), or the gate open. */
bool cfg_simple_open(const iotc_cfg_simple_t *r);

#endif /* CFG_SIMPLE_PRIVATE_H */
