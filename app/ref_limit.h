/*
 * The reference applications' limits on what they are told to do (CMD-3;
 * docs/command-guide.md, section 3.3): some at once, then one more each
 * so many seconds. Each kind has its own, so that a flood of one doesn't keep
 * out another.
 *
 * Only time gives one back, and the time is the device's own, since it
 * started: never the date, and never a message. now_s never goes back
 * (ref_uptime_s()). One task's only: the client's.
 */
#ifndef REF_LIMIT_H
#define REF_LIMIT_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t burst;     /* at once, at least 1 */
    uint32_t every_s;   /* then one more each, at least 1 */
} ref_limit_rule_t;

/* Start with { 0, now }. What outlives a restart is used, if it is stored. */
typedef struct {
    uint32_t used;      /* of the burst */
    uint32_t since_s;   /* when time last gave one back */
} ref_limit_t;

/* Is there one left? First gives back what time has. */
bool ref_limit_left(ref_limit_t *l, const ref_limit_rule_t *r, uint32_t now_s);
/* The same, and if there is, it is used now. */
bool ref_limit_take(ref_limit_t *l, const ref_limit_rule_t *r, uint32_t now_s);

/* Something was refused for its limit. That is a problem in the health report
 * (iotc_health_problem()), which counts each one, until none has been for an
 * hour. Start with zeros. */
#define REF_REFUSED_S 3600U

typedef struct {
    bool active;
    uint32_t last_s;
    uint32_t count;     /* since the start */
    uint32_t logged;    /* of them, by the last line in the log */
    uint32_t logged_s;
} ref_refused_t;

void ref_refused_now(ref_refused_t *p, uint32_t now_s);
/* Is there something to log, with the count? The first at once, then at most a line
 * a second, or a flood fills the log. Asked after each, and by the main loop. */
bool ref_refused_log(ref_refused_t *p, uint32_t now_s);
/* true, once: it is over. The main loop asks. */
bool ref_refused_over(ref_refused_t *p, uint32_t now_s);

#endif /* REF_LIMIT_H */
