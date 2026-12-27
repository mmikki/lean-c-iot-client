/* A client that the test plays, for the health report's module alone
 * (test_health_modem.c, test_health_threads.c): always connected, and it
 * keeps the last report until the test answers it. The platform's lock is a
 * real mutex, which also finds one taken twice. */
#ifndef PLAYED_CLIENT_H
#define PLAYED_CLIENT_H

#include "iotc/iotc_health.h"

extern iotc_health_t health;
extern iotc_t client;
extern char last_report[IOTC_HEALTH_PAYLOAD_MAX + 1];
extern unsigned int reports;                /* since played_start() */
extern unsigned int wakes;                  /* pal_wake()'s calls */
extern char left_out[256];                  /* the parts that health.left_out named, each with a space after it */
extern bool segments_known;                 /* pal_segments() */
extern uint32_t segments_sent, segments_resent;
extern iotc_status_t (*platform_part)(iotc_json_writer_t *w);   /* pal_health(); NULL writes nothing */
extern iotc_stats_t played_stats;

/* A new module on a new client, with the clock at 0. */
void played_start(void);
/* The time goes on, with a step at least each hour and one now. */
void played_run_s(uint32_t s);
/* One step now, as after a wake. */
void played_step(void);
/* While true, the server answers each report at once. */
extern bool played_answers;
/* The server answers the report on its way, or never does. */
void played_answer(bool arrives);
/* Time until a report goes: it is in last_report, not yet answered. */
void played_report(void);

#endif /* PLAYED_CLIENT_H */
