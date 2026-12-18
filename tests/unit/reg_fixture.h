/* The registration module over the connected client fixture, shared by
 * test_reg.c and test_cfg_simple.c (reg_fixture.c). */
#ifndef REG_FIXTURE_H
#define REG_FIXTURE_H

#include "fixture.h"
#include "iotc/iotc_reg.h"

#define SERIAL "SX100-000300"
#define TOPIC_ACK "c2d/" SERIAL "/register/ack"
#define TOPIC_CONFIG "c2d/" SERIAL "/config/+"
#define TOPIC_REGISTER "d2c/" SERIAL "/register"
#define REFUSED_MS 60000U

extern iotc_reg_t reg;
extern iotc_reg_config_t rcfg;
extern iotc_reg_event_t reg_events[16];
extern unsigned int n_reg_events;
extern char refused_reason[IOTC_REG_REASON_MAX + 1];
extern char held_reason[IOTC_REG_REASON_MAX + 1];   /* "(none)" for a hold without one */
extern char req[9];                 /* the last registration's request ID */
extern unsigned int section_calls;
extern iotc_status_t section_status;
extern iotc_reg_section_t sections[2];   /* "app", then "big", too big to fit */
/* Set by the test: on_reg_event() calls it too, with each event. */
extern void (*also_on_reg_event)(const iotc_reg_event_t *e);
/* Set by the test: reg_defaults() calls it last, for the test's own. */
extern void (*after_reg_defaults)(void);
/* Set by the test: attach_reg() calls it before iotc_reg_init(), to start
 * the configuration model, which attaches before registration as an
 * application starts them. */
extern void (*before_reg)(void);
/* Set by the test: the model subscribes to c2d/{serial}/config/+, which
 * subacks() then expects, before the registration's own SUBSCRIBE. */
extern bool with_config_sub;

/* The example's platform section (register.schema.json). */
iotc_status_t example_platform(iotc_json_writer_t *w);
/* The module's configuration: the application's section; no model. */
void reg_defaults(void);
void attach_reg(void);
void connected_with_reg(void);
unsigned int count_reg(iotc_reg_event_type_t type);
/* The SUBSCRIBEs, in order, answered with SUBACKs: config_code only with
 * with_config_sub. */
void subacks_with(uint8_t ack_code, uint8_t config_code);
void subacks(void);
/* The registration that went next: QoS 0 to d2c/{serial}/register. Its
 * request ID goes to req. */
fake_publish_t registration(void);
/* The cloud's acknowledgement. */
void ack_json(const char *json);
void ack(const char *id, const char *result, const char *reason);
/* Connected, subscribed, registered and stored. */
void registered(void);
/* The last log event with this name, or -1. */
int last_log(const char *event);
/* Step at each deadline until t, without anything arriving. */
void run_until(uint32_t t);
/* Step at each deadline until the module sends again, at most limit_ms
 * on: the registration, and the wait since sent_at. */
uint32_t next_registration(uint32_t sent_at, uint32_t limit_ms);

#endif
