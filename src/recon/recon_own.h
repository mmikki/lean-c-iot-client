/*
 * Within the reconciliation module: the client's own reconciled domains,
 * debug and mqtt (recon_own.c). Every device has them, before the
 * application's; their handlers take the module as ctx.
 */
#ifndef RECON_OWN_H
#define RECON_OWN_H

#include "iotc/iotc_recon.h"

extern const iotc_recon_domain_t recon_own_domains[RECON_OWN_DOMAINS];

#endif /* RECON_OWN_H */
