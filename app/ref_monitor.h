/*
 * The reference applications' system monitor (docs/api-design.md, section
 * 39; docs/maintenance-guide.md, section 5): what it asks, what counts as an
 * answer, and when silence is long enough to act. Only decisions, shared by
 * Linux and FreeRTOS: no clock, no storage and no restart of its own.
 *
 * One rule: any answer from the cloud to this device counts, also one that
 * holds or refuses it. The danger is a monitor that restarts devices because
 * the cloud is down, so its restarts are few, and each that didn't help
 * makes the next one later.
 *
 * Times are in seconds since the start of the system, from a clock that only
 * runs forward, never the date.
 */
#ifndef REF_MONITOR_H
#define REF_MONITOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- Asking: the program that holds the connection --------------------------- */

/* {"id":"5f3a90c1"} on d2c/{serial}/check; the answer is the same on
 * c2d/{serial}/check/ack. */
#define REF_CHECK_ID_LEN 8U
#define REF_CHECK_MAX 24U          /* the message, with its terminator */

typedef enum {
    REF_CHECK_NOTHING,
    REF_CHECK_ASK,                 /* publish ref_check_message() */
    REF_CHECK_RECONNECT            /* no answer for two intervals: a new connection */
} ref_check_t;

typedef struct {
    uint32_t every_s;              /* 0: off */
    uint32_t heard_s;              /* the last answer; at first, the start */
    uint32_t ask_s;                /* when to ask next */
    uint32_t reconnect_s;          /* when to connect again, if no answer comes */
    char id[REF_CHECK_ID_LEN + 1U];   /* the question not answered yet; "": none */
} ref_check_state_t;

/* every_s: how often to ask, such as 43200, twice a day. Without an answer it
 * asks again after a twelfth of it, and connects again after twice as long. */
void ref_check_start(ref_check_state_t *c, uint32_t every_s, uint32_t now_s);

/* What to do now, once. connected: there is a connection. open: the cloud
 * has stored the registration, so a check may be published. random: a new
 * number for each call. */
ref_check_t ref_check_look(ref_check_state_t *c, uint32_t now_s, bool connected, bool open, uint32_t random);

/* The question, after REF_CHECK_ASK; its length. */
size_t ref_check_message(const ref_check_state_t *c, char *out, size_t cap);

/* A message on the answer's topic. true: it answers the last question, and
 * nothing had before. A retained one never does. */
bool ref_check_answer(ref_check_state_t *c, const uint8_t *msg, size_t len, bool retained);

/* The cloud answered: a check, a registration, or with a refusal. */
void ref_check_heard(ref_check_state_t *c, uint32_t now_s, uint32_t random);

/* Is this code of the server's, for a refused connection (MQTT 5's, as the
 * client gives it), a decision about this device? A busy or unavailable
 * server, and any code not known here, isn't one. */
bool ref_check_refusal(uint8_t code);

/* --- Judging: something else than that program -------------------------------- */

typedef struct {
    uint32_t service_s;            /* restart the program and the network */
    uint32_t restart_s;            /* restart the system: the first time */
    uint32_t longest_s;            /* the longest wait for the next one */
    uint32_t spread_s;             /* at most this much is added, at random */
    uint32_t hold_s;               /* the product may put a restart off for this long */
} ref_monitor_conf_t;

/* 2 and 3 days, 14 days, 6 hours, 1 day. */
#define REF_MONITOR_DEFAULTS { 172800U, 259200U, 1209600U, 21600U, 86400U }

/* Each step after the one before it. */
bool ref_monitor_conf_ok(const ref_monitor_conf_t *conf);

/* What outlives a restart. An answer clears it. */
typedef struct {
    uint32_t restarts;             /* by the monitor, in a row */
    uint32_t silent_s;             /* the silence before them, together */
} ref_monitor_rec_t;

#define REF_MONITOR_TEXT_MAX 24U

/* "RESTARTS SILENT_S\n". Reading takes nothing but such a line. */
size_t ref_monitor_write(const ref_monitor_rec_t *r, char *text, size_t cap);
bool ref_monitor_read(ref_monitor_rec_t *r, const char *text, size_t len);

typedef enum {
    REF_MONITOR_NOTHING,
    REF_MONITOR_SERVICE,           /* the caller does it once in a silence */
    REF_MONITOR_RESTART            /* first ref_monitor_count(), stored */
} ref_monitor_step_t;

typedef struct {
    const ref_monitor_rec_t *rec;  /* NULL: damaged, or it can't be stored: the longest wait */
    uint32_t silent_s;             /* since the last answer, or the start */
    uint32_t random;               /* the same during one start of the system */
    bool updating;                 /* an update is under way: it has limits of its own */
    bool put_off;                  /* the product asks to wait */
} ref_monitor_now_t;

ref_monitor_step_t ref_monitor_step(const ref_monitor_conf_t *conf, const ref_monitor_now_t *now);

/* The record after one more restart, after silent_s of silence. */
void ref_monitor_count(ref_monitor_rec_t *r, uint32_t silent_s);

#endif /* REF_MONITOR_H */
