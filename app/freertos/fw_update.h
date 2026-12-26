/*
 * The reference firmware's signed update (docs/api-design.md, section 40):
 * the order's version is read over MQTT (ref_fetch.h) into the place that
 * doesn't run, checked with MCUboot's own code, and left to the boot loader
 * to start on trial. The firmware then confirms itself, once it has shown
 * that it can be updated again.
 *
 * It is a module of the client (iotc_module.h), so that a held device can
 * ask for its update too. It keeps to the client's rule by itself: it asks
 * only once the cloud has answered the registration, and never while refused.
 *
 * The client's task only.
 */
#ifndef FW_UPDATE_H
#define FW_UPDATE_H

#include <stdbool.h>
#include <stdint.h>

#include "iotc/iotc.h"
#include "ref_fetch.h"
#include "update_rules.h"

#define FW_UPDATE_TRIAL_MS (15U * 60U * 1000U)

typedef void (*fw_update_log_t)(const char *level, const char *event, const char *fields, ...)
    __attribute__((format(printf, 3, 4)));

/* At the start, before the first registration: what became of the last
 * update. Then attached to the client, before its first step. trial_ms: how
 * long a new version has. fetch_ms: how long a download may take
 * (REF_FETCH_LIMIT_MS). IOTC_E_STATE if no boot loader started this
 * firmware: it then takes no updates. */
iotc_status_t fw_update_start(iotc_t *client, iotc_pal_t *pal, uint32_t trial_ms, uint32_t fetch_ms,
                              fw_update_log_t log);

/* The version that runs: the signed header's, or without a boot loader
 * the one given. */
const char *fw_update_version(const char *without);

/* The last update; NULL if there was none. */
const upd_record_t *fw_update_last(void);

/* Subscribe to the pieces: at each connection. */
void fw_update_connected(void);
/* The cloud has answered the registration with `stored` or `hold`, or no longer. */
void fw_update_answered(bool answered);

/* An order. false if it isn't taken: one is under way, or on trial. */
bool fw_update_order(const char *id, const char *version);

typedef enum {
    FW_UPDATE_NOTHING,
    FW_UPDATE_REPORT,       /* the result has changed: register again */
    FW_UPDATE_RESTART       /* the new version is ready: restart into it */
} fw_update_do_t;

/* From the client's loop. can_be_updated: the registration is answered and
 * maintenance is subscribed, the proof that a trial needs. */
fw_update_do_t fw_update_look(uint32_t now, bool can_be_updated);

/* Reading, or on trial: no other reason to restart may interrupt it. */
bool fw_update_under_way(void);

/* The trial's time is up: don't feed the watchdog again. */
bool fw_update_trial_over(uint32_t now);

#endif /* FW_UPDATE_H */
