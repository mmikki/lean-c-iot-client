/*
 * lean-c-iot-client: the health report's part about the modem, `cellular`
 * (HLT-6). Optional, and beside iotc_health.h: a product without a modem
 * doesn't include it, and pays nothing. docs/api-design.md, section 49; the
 * rules for a modem's driver are in docs/health-report.md, section 3.
 *
 * The driver says what the modem said, when it says it. The module counts,
 * and keeps the times, the lowest SINR and the last loss.
 */
#ifndef IOTC_HEALTH_MODEM_H
#define IOTC_HEALTH_MODEM_H

#include "iotc_health.h"

/* A level that the modem doesn't give. */
#define IOTC_HEALTH_UNKNOWN INT16_MIN
/* Different causes that are counted, for refusals and for the data
 * connection each. */
#define IOTC_HEALTH_CAUSES 8

typedef enum {
    IOTC_HEALTH_TECH_UNKNOWN,
    IOTC_HEALTH_TECH_GSM,
    IOTC_HEALTH_TECH_LTE_M,
    IOTC_HEALTH_TECH_NB_IOT,
    IOTC_HEALTH_TECH_LTE,
    IOTC_HEALTH_TECH_UMTS,
    IOTC_HEALTH_TECH_NR
} iotc_health_tech_t;

typedef enum {
    IOTC_HEALTH_ADDRESS_UNKNOWN,
    IOTC_HEALTH_ADDRESS_PUBLIC,
    IOTC_HEALTH_ADDRESS_PRIVATE,    /* the operator's address translation is in between */
    IOTC_HEALTH_ADDRESS_IPV6
} iotc_health_address_t;

/* Who refused: the network (its cause is mobility management's), or the
 * data connection (session management's). */
typedef enum {
    IOTC_HEALTH_LAYER_NETWORK = 1,
    IOTC_HEALTH_LAYER_PDP = 2
} iotc_health_layer_t;

/* How the modem is now. Set all of it with memset() first: 0 is not known.
 * The connection is there while registered and data both are. */
typedef struct {
    bool registered;                /* with the network, by any technology */
    bool data;                      /* the data connection: the PDP context, in 4G the PDN connection */
    bool roaming;
    bool asked;                     /* the device ended it itself, such as to sleep: no loss */
    iotc_health_tech_t tech;
    iotc_health_address_t address;
    uint8_t cause;                  /* 3GPP's, why the data connection ended. One that comes later: the same
                                     * state again, with it */
    char operator_code[7];          /* the MCC and MNC, 5 or 6 digits */
    uint32_t cell;                  /* only compared with the last one, never told (HLT-9) */
} iotc_health_modem_state_t;

/* What the modem measures: IOTC_HEALTH_UNKNOWN for a level it doesn't
 * give, 0 for the band, and -1 for the last two. */
typedef struct {
    int16_t rsrp_dbm;               /* 4G and later */
    int16_t rsrq_db;
    int16_t sinr_db;
    int16_t rssi_dbm;               /* 2G and 3G */
    uint16_t band;
    int8_t ber_class;               /* 2G's RXQUAL, 0 to 7 */
    int8_t repeat_level;            /* LTE-M's and NB-IoT's coverage enhancement level, 0 to 3 */
} iotc_health_signal_t;

/* Private. */
typedef struct {
    uint8_t cause[IOTC_HEALTH_CAUSES];
    uint32_t n[IOTC_HEALTH_CAUSES];     /* 0: a free place */
} iotc_health_causes_t;

typedef struct {
    uint32_t last;                      /* the modem's own count */
    uint32_t kb;
    uint32_t rest;                      /* bytes, under 1000 */
} iotc_health_bytes_t;

/* The part. Its storage is the application's; its fields are private, and
 * may change in any release. All under pal_lock(). */
typedef struct {
    iotc_health_t *h;
    iotc_health_modem_state_t now;
    iotc_health_signal_t signal;
    bool given;                         /* the driver has said something */
    bool fresh;                         /* the levels are new since the last report that arrived */
    bool renewed;                       /* and since the last one written */
    bool no_network;                    /* the modem finds none */
    bool up;                            /* registered, with a data connection */
    bool down;                          /* lost, and not yet back */
    bool lost_new;                      /* the loop has yet to give it its time */
    bool back_new;
    bool no_cause;                      /* the data connection ended, and why isn't known yet */
    bool bytes_known;
    uint8_t tech_timed;                 /* whose time runs */
    int16_t sinr_min;                   /* since the last report written */
    int16_t sinr_min_told;              /* and of those that haven't arrived */
    uint32_t timed_s;
    uint32_t tech_s[IOTC_HEALTH_TECH_NR + 1];
    uint32_t registrations_lost;
    uint32_t pdp_drops;
    uint32_t pdp_failures;
    uint32_t cell_changes;
    uint32_t resets;
    iotc_health_causes_t rejects;
    iotc_health_causes_t pdp_causes;
    iotc_health_bytes_t tx;
    iotc_health_bytes_t rx;
    uint32_t up_at_s;
    uint32_t lost_at_s;
    struct {
        bool any;
        bool ended;
        bool final;                     /* the modem started anew: the layer stays */
        uint8_t layer;
        uint8_t cause;
        int16_t rsrp_dbm;
        int16_t sinr_db;
        uint32_t lasted_s;
        uint32_t down_s;
    } loss;
} iotc_health_modem_t;

/* The client's task, after iotc_health_init() and before the first
 * iotc_step(). IOTC_E_ARG for a NULL; IOTC_E_STATE before
 * iotc_health_init(). */
iotc_status_t iotc_health_modem_init(iotc_health_modem_t *m, iotc_health_t *h);

/* The rest: any task, usually the driver's own. None blocks: they only
 * store (EVT-2). */

/* At each change, as soon as the modem tells it. */
void iotc_health_modem_state(iotc_health_modem_t *m, const iotc_health_modem_state_t *now);
/* An attempt was refused: to register, or to open the data connection.
 * cause is 3GPP's, or 0: not known, or the maker's own. */
void iotc_health_modem_refused(iotc_health_modem_t *m, iotc_health_layer_t layer, uint8_t cause);
/* The modem started anew, by itself or because the device made it. */
void iotc_health_modem_restarted(iotc_health_modem_t *m);
/* The levels, whenever they were read: while the radio is on anyway. NULL:
 * the modem finds no network. */
void iotc_health_modem_signal(iotc_health_modem_t *m, const iotc_health_signal_t *s);
/* Bytes sent and received, as the modem counts them. The first call says
 * where the count begins, so make it at the start; a smaller number than
 * before means that the modem began again. */
void iotc_health_modem_data(iotc_health_modem_t *m, uint32_t tx_bytes, uint32_t rx_bytes);

#endif /* IOTC_HEALTH_MODEM_H */
