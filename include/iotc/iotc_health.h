/*
 * lean-c-iot-client: the health report's module (HLT-1 to HLT-9). Optional.
 * It sends how the device is to d2c/{serial}/health: every hour, and at
 * once when a problem begins or ends. docs/api-design.md, section 48; what
 * the report says and why is in docs/health-report.md, and its fields in
 * api/schemas/health.schema.json.
 *
 * It takes the client's peaks (iotc_peaks_take()), so the application
 * doesn't. The platform layer needs pal_health() and pal_segments().
 */
#ifndef IOTC_HEALTH_H
#define IOTC_HEALTH_H

#include "iotc.h"
#include "iotc_json.h"
#include "iotc_module.h"

#if IOTC_HEALTH_PAYLOAD_MAX < 900 || IOTC_HEALTH_PAYLOAD_MAX > 1200
#error "IOTC_HEALTH_PAYLOAD_MAX is 900 to 1200 (HLT-7)"
#endif

/* The interval between regular reports, in seconds, as the contract has it. */
#define IOTC_HEALTH_INTERVAL_S 3600U
#define IOTC_HEALTH_INTERVAL_MIN_S 300U
#define IOTC_HEALTH_INTERVAL_MAX_S 86400U
/* Problems at the same time, and the application's sections. */
#define IOTC_HEALTH_PROBLEMS 8
#define IOTC_HEALTH_SECTIONS_MAX 6

/* A part of the product's own: write the members of one JSON object, as a
 * section of the registration (REG-10). Called in the client's task, for
 * each report: it doesn't block. One that writes nothing, fails or doesn't
 * fit is left out, and the report goes without it. */
typedef iotc_status_t (*iotc_health_section_fn)(iotc_json_writer_t *w, void *ctx);

typedef struct {
    const char *name;           /* a lower-case name that isn't one of the report's own parts */
    iotc_health_section_fn write;
    void *ctx;
} iotc_health_section_t;

typedef struct {
    const iotc_health_section_t *sections;  /* kept, not copied */
    size_t n_sections;
    uint32_t interval_s;                    /* 0: IOTC_HEALTH_INTERVAL_S */
} iotc_health_config_t;

/* What the device is connected with (HLT-6). */
typedef enum {
    IOTC_HEALTH_LINK_ETHERNET = 1,
    IOTC_HEALTH_LINK_CELLULAR,
    IOTC_HEALTH_LINK_WIFI,
    IOTC_HEALTH_LINK_OTHER
} iotc_health_link_t;

/* The modem's part (iotc_health_modem.h), through which a product without
 * a modem doesn't link it. Private. */
typedef struct {
    iotc_status_t (*write)(iotc_json_writer_t *w, void *part);
    void (*give_times)(void *part);     /* under pal_lock(), as the next */
    void (*arrived)(void *part);
} iotc_health_part_t;

/* A problem's place. Private. */
typedef struct {
    const char *code;           /* NULL: free */
    uint32_t since_s;
    uint32_t ended_s;
    uint32_t count;
    bool active;
    bool begun;                 /* the loop has yet to give it its time */
    bool over;                  /* the same, for its end */
    bool told;                  /* as it is now, in the last report written */
} iotc_health_item_t;

/* The module. Its storage is the application's, as the client's is; its
 * fields are private, and may change in any release. */
typedef struct {
    iotc_module_t m;                /* first: the hooks get it */
    iotc_t *c;
    iotc_health_config_t cfg;
    uint32_t interval_s;            /* the one in use */
    char topic[IOTC_SERIAL_MAX + sizeof("d2c//health")];

    /* The time since the start, past the clock's wrap. */
    uint32_t last_ms;
    uint32_t part_ms;
    uint32_t uptime_s;

    /* When the next report goes. */
    uint32_t since_ms;              /* since the last one went; stops at two days */
    uint32_t problem_wait_ms;       /* between a report and one for a problem */
    uint32_t failed_wait_ms;        /* after one that didn't arrive; 0: it did */
    uint32_t go_ms;                 /* not before, while `spread` */
    bool ever;                      /* one has gone */
    bool over_limit;                /* the problem publish_limit is there (MQTT-12) */
    bool config_waits;              /* the problem config_waits is (CMD-4) */
    bool telling;                   /* the device may tell, as of the last step */
    bool spread;                    /* a random wait after connecting */
    bool no_qos1;                   /* the server takes none: nothing on this connection */

    /* The report on its way: one at a time. */
    bool in_flight;
    bool quiet;                     /* no problem had changed when it was written */
    uint32_t id;
    iotc_peaks_t peaks;             /* taken, and not yet acknowledged */

    /* Under pal_lock(): any task writes them. */
    bool changed;                   /* a problem began or ended, and no report has gone since */
    bool work_given;
    uint32_t expected;
    uint32_t done;
    iotc_health_item_t problems[IOTC_HEALTH_PROBLEMS];
    struct {
        uint8_t type;               /* iotc_health_link_t; 0: nobody has said */
        bool said;                  /* by iotc_health_link(), so the modem's state doesn't count */
        bool up;
        bool down;                  /* lost, and not yet back */
        bool lost_new;              /* the loop has yet to give it its time */
        bool back_new;
        uint32_t downs;
        uint32_t down_s;            /* without the outage that goes on */
        uint32_t since_s;
        uint32_t switches;
    } link;

    /* Set once, by iotc_health_modem_init(). */
    void *modem;
    const iotc_health_part_t *modem_part;

    char payload[IOTC_HEALTH_PAYLOAD_MAX];
} iotc_health_t;

/* The client's task, between iotc_init() and the first iotc_step().
 * Attaches the module. IOTC_E_ARG for a section's name that the contract
 * doesn't take, that is taken twice or is the report's own, or for an
 * interval outside 300 s to a day; IOTC_E_STATE before iotc_init(). */
iotc_status_t iotc_health_init(iotc_health_t *h, iotc_t *c, const iotc_health_config_t *cfg);

/* Any task (HLT-4). How much work the application should have done, and how
 * much it did, in the product's own units: added to the sums since the
 * start. Count the expected work where it can't hang with the work itself,
 * such as from a timer. Without a call the report has no `app`, which tells
 * the cloud that the application gives none. */
void iotc_health_work(iotc_health_t *h, uint32_t expected, uint32_t done);

/* Any task (HLT-4). A problem begins (active) or ends. code is a short,
 * fixed, lower-case name, such as "sensor_read": kept, not copied, so a
 * constant. Beginning again one that hasn't ended only counts it once more.
 * IOTC_E_ARG for a code that the contract doesn't take, and IOTC_E_FULL for
 * a ninth problem at the same time. The client has two of its own:
 * "publish_limit" (MQTT-12), while the application publishes too much, and
 * "config_waits" (CMD-4), while the cloud changes a domain too often. */
iotc_status_t iotc_health_problem(iotc_health_t *h, const char *code, bool active);

/* Any task (HLT-6). What the device uses now, and whether it has a network
 * there: at the start, and at each change. Another type than before counts
 * as a switch. Without a network from the start isn't a loss: every modem
 * needs some seconds. A device whose modem is its only connection needn't
 * call it: the modem's part says it (iotc_health_modem.h). */
void iotc_health_link(iotc_health_t *h, iotc_health_link_t type, bool up);

#endif /* IOTC_HEALTH_H */
