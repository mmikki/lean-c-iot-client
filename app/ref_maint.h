/*
 * The reference applications' maintenance (app/iotc_ref.c and
 * app/freertos/iotc_ref_fw.c): an order on c2d/{serial}/maint to restart
 * the device, done once and not too often (docs/api-design.md, sections 35
 * and 61; docs/maintenance-guide.md, section 3).
 *
 * {"op":"restart","id":"r-17"}: the ID is needed, 1 to REF_NAME_MAX
 * characters of [A-Za-z0-9._:-]. The ID of one of the last orders done isn't
 * done again, and a retained order never. There is no reply, as a held
 * device can send none: the next registration has the last order done.
 *
 * An ID stops only a repeat. Whoever may send orders can send a new one each
 * time, so restarts and updates each have a limit: REF_MAINT_BURST at once,
 * then one an hour, and one each 6 hours. What was used is in storage, or a
 * restart would clear it. Only the time that the device runs gives it back.
 *
 * The client's task only. The message handler calls ref_maint_order(),
 * which only notes the order, so the message is acknowledged. The main
 * loop then calls ref_maint_done(), and if that says so, stops the
 * application's work and restarts.
 *
 * {"op":"update","id":"u-42","version":"1.3.0"} (section 38) is for an
 * application that has said it can update, by ref_maint_t.updates. The version
 * has the ID's characters: who installs it checks it further. The main loop hands
 * it on, and calls ref_maint_taken().
 */
#ifndef REF_MAINT_H
#define REF_MAINT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "iotc_pal.h"
#include "ref_commands.h"
#include "ref_limit.h"

/* Its records in the PAL's storage. The first has the last order done and is
 * as it was in release 0.4.0, so that an update or a way back doesn't forget
 * it. The second has the last ones, and what is used of the limits. It is
 * written first: if the power fails between the two, the next start sees that
 * the order was counted, but not done. */
#define REF_MAINT_RECORD "ref_maint"
#define REF_ORDERS_RECORD "ref_orders"

#define REF_MAINT_BURST 3U
#define REF_RESTART_EVERY_S 3600U    /* then one more each */
#define REF_UPDATE_EVERY_S 21600U    /* each writes the whole software */
#define REF_ORDERS_MAX 4U            /* the last orders done, by their IDs */
/* What can't be stored can't be counted. So without storage an order to
 * restart is only done once the device has run this long: full storage may be what
 * the restart is for, but it mustn't become a loop. */
#define REF_UNSTORED_S 600U

typedef enum {
    REF_ORDER_RESTART,      /* to do: ref_maint_t.asked */
    REF_ORDER_UPDATE,       /* to do: ref_maint_t.update */
    REF_ORDER_DONE,         /* one of the last done, again; or one is under way */
    REF_ORDER_TOO_OFTEN,
    REF_ORDER_RETAINED,
    REF_ORDER_UNKNOWN,      /* another "op" */
    REF_ORDER_MALFORMED
} ref_order_t;

typedef struct {
    char last[REF_NAME_MAX + 1U];   /* the last order done, as read at the start; "": none */
    char next[REF_NAME_MAX + 1U];   /* the one asked for */
    bool asked;
    bool counted;                   /* by the update it belongs to */
    bool updates;                   /* set after ref_maint_start(): this device takes updates */
    bool update;                    /* one is asked for: */
    char update_id[REF_NAME_MAX + 1U];
    char version[REF_NAME_MAX + 1U];
    char before[REF_ORDERS_MAX][REF_NAME_MAX + 1U];   /* the last ones done, the newest first */
    ref_limit_rule_t restart_rule;
    ref_limit_rule_t update_rule;
    ref_limit_t restarts;
    ref_limit_t updated;
} ref_maint_t;

/* At the start: what is in storage. true if this is the
 * first start since the last order was done. The mark that says so is then cleared,
 * which writes its record again. Times are since the start (ref_uptime_s()). */
bool ref_maint_start(ref_maint_t *m, iotc_pal_t *pal);

/* After ref_maint_start(): another interval for both limits, at least 1. It is for
 * tests, and for whoever starts the program; nothing the cloud sends may set it. */
void ref_maint_every(ref_maint_t *m, uint32_t every_s);

/* Read an order, and note it if it is one to do. */
ref_order_t ref_maint_order(ref_maint_t *m, const uint8_t *order, size_t len, bool retained, uint32_t now_s);

/* Before the restart: keep the order as the last one done. mark: the next
 * ref_maint_start() shall say so; false on a device that knows by itself
 * why it was reset, and is spared a write. true: restart, whether or not it
 * was *kept. false: it couldn't be kept, too soon after the start, and the
 * order is dropped. */
bool ref_maint_done(ref_maint_t *m, iotc_pal_t *pal, bool mark, uint32_t now_s, bool *kept);

/* The update asked for is handed on: keep it as the last order done. The
 * same one again is then not taken, whatever becomes of it. */
iotc_status_t ref_maint_taken(ref_maint_t *m, iotc_pal_t *pal, uint32_t now_s);

/* An installed update needs a restart: as if ordered with its ID, but it was
 * counted when it was taken, so ref_maint_done() always says true. */
void ref_maint_restart(ref_maint_t *m, const char *id);

/* The order's name in the log: "restart", "update", "done", "too_often", "retained",
 * "unknown" or "malformed". */
const char *ref_order_name(ref_order_t o);

#endif /* REF_MAINT_H */
