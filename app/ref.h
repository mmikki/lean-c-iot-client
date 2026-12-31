/*
 * The reference application's parts (app/iotc_ref.c): what the shared
 * code gives a configuration model's file, and what each gives back. One
 * model in each binary (api-design.md, section 25): app/ref_recon.c in
 * iotc-ref, the default, and app/ref_simple.c in iotc-ref-simple, for
 * teaching.
 */
#ifndef REF_H
#define REF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "iotc/iotc.h"
#include "iotc/iotc_health.h"
#include "iotc/iotc_reg.h"

/* --- From app/iotc_ref.c ---------------------------------------------------------- */

extern iotc_t client;
/* ms between telemetry publishes, 0: none. The telemetry domain sets it. */
extern uint32_t every;
/* --fallback-span-ms: the mqtt domain's fallback span, for tests; 0: the
 * default. The reconciled model's only. */
extern uint32_t fallback_span_ms;
/* --storage-retry-ms: how soon a start storage refused is tried again, for
 * tests; 0: the default. The reconciled model's only. */
extern uint32_t storage_retry_ms;
/* --change-every-ms: how soon the next change of a domain is taken, for
 * tests; 0: the default. The reconciled model's only. */
extern uint32_t change_every_ms;
/* The health report's module with --health, or NULL. The reconciled model
 * takes its domain, "health". */
extern iotc_health_t *health;
/* --site-dir: where a site gateway's domains, "site" and "readings", are
 * left for its other programs, or NULL. The reconciled model's only. */
extern const char *site_dir;

/* One JSON line on stderr: {"level":...,"module":"app","event":"app.<event>", then fields. */
void app_log(const char *level, const char *event, const char *fields, ...);
/* s as the inside of a JSON string, in a static buffer. */
const char *escaped(const uint8_t *s, size_t len);

/* The telemetry domain's settings (CFG-10): a capability, so off until
 * the cloud enables it, and an interval given whenever it is on. */
#define REF_INTERVAL_MIN_S 1U
#define REF_INTERVAL_MAX_S 86400U

/* --- From the configuration model's file ------------------------------------------- */

/* The model's name, for the usage: "reconciled" or "simple". */
extern const char *const ref_model_name;

/* The options it needs with --register: a message for the config_error,
 * or NULL. */
const char *ref_model_options(bool state_dir, bool forwarder);

/* After iotc_init(), the forwarder and the health report, before registration: the model
 * started, the kept domains applied. fwd is the forwarder's reconciled
 * domain, or NULL. */
iotc_status_t ref_model_start(const void *fwd);

/* Its place in the registration. */
iotc_reg_model_t ref_model_hook(void);

#endif /* REF_H */
