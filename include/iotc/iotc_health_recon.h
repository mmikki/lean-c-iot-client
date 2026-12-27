/*
 * lean-c-iot-client: the health report's interval as a configuration domain
 * of the reconciled model (HLT-5, RCN-12), apart from iotc_health.h, so a
 * product without that model needs none of it. docs/api-design.md, section
 * 48.9; api/schemas/recon/domains/health.schema.json.
 */
#ifndef IOTC_HEALTH_RECON_H
#define IOTC_HEALTH_RECON_H

#include "iotc_health.h"
#include "iotc_recon.h"

/* The domain `health`, for the application's list (iotc_recon_config_t):
 * {} for the interval that iotc_health_init() was given, or
 * {"interval_s": 300 to 86400}. A new one counts from the last report.
 * iotc_recon_init() applies the stored content, so iotc_health_init() comes
 * before it. */
iotc_recon_domain_t iotc_health_recon_domain(iotc_health_t *h);

#endif /* IOTC_HEALTH_RECON_H */
