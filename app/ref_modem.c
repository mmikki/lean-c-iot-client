/* An example driver for a modem: ref_modem.h. */
#include "ref_modem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NONE 0xFFU
#define CID 1

/* In the order they are asked. */
enum {
    NO_ECHO,
    TELL_4G,        /* the modem tells each change by itself */
    TELL_2G,
    TELL_DATA,
    REGISTERED_4G,
    REGISTERED_2G,
    NETWORK,        /* technology, operator and band */
    DATA,
    ADDRESS,
    LEVELS,
    COMMANDS
};

static const char *const commands[COMMANDS] = {
    "ATE0",      "AT+CEREG=2",  "AT+CGREG=2", "AT+CGEREP=2",  "AT+CEREG?",
    "AT+CGREG?", "AT+QNWINFO", "AT+CGACT?",  "AT+CGPADDR=1", "AT+QCSQ",
};

#define BIT(c) (1UL << (c))
#define EVERYTHING (BIT(COMMANDS) - 1UL)
#define REGISTRATION (BIT(REGISTERED_4G) | BIT(REGISTERED_2G))

void ref_modem_start(ref_modem_t *d, iotc_health_modem_t *part, uint32_t now_s)
{
    memset(d, 0, sizeof(*d));
    d->part = part;
    d->to_ask = EVERYTHING;
    d->asked = NONE;
    d->signal_s = now_s;
}

void ref_modem_radio_on(ref_modem_t *d, uint32_t now_s)
{
    if (now_s - d->signal_s >= REF_MODEM_SIGNAL_MIN_S) {
        d->to_ask |= BIT(LEVELS);
    }
}

/* Registered by any technology: on a move from one to the other the modem
 * tells the end of the one and the beginning of the other apart. */
static void tell(ref_modem_t *d)
{
    d->now.registered = d->by_4g || d->by_2g;
    iotc_health_modem_state(d->part, &d->now);
}

/* The answer's end. Both registrations are known: now it shows whether
 * there is one. */
static void on_done(ref_modem_t *d)
{
    const bool both = d->asked == REGISTERED_2G && (d->to_ask & REGISTRATION) == 0U;

    d->asked = NONE;
    if (both) {
        tell(d);
    }
}

const char *ref_modem_command(ref_modem_t *d, uint32_t now_s)
{
    if (d->asked != NONE) {
        if (now_s - d->asked_s < REF_MODEM_ANSWER_S) {
            return NULL;
        }
        on_done(d);     /* no answer: the modem may have started anew, and then says so */
    }
    if (now_s - d->signal_s >= REF_MODEM_SIGNAL_S) {
        d->to_ask |= BIT(LEVELS);
    }
    for (uint8_t c = 0; c < COMMANDS; c++) {
        if ((d->to_ask & BIT(c)) != 0U) {
            d->to_ask &= ~BIT(c);
            d->asked = c;
            d->asked_s = now_s;
            d->signal_s = c == LEVELS ? now_s : d->signal_s;
            return commands[c];
        }
    }
    return NULL;
}

/* --- What the modem says ------------------------------------------------------------ */

/* The fields after "+NAME: ", at most n: numbers, or in quotes. Returns how
 * many there are. Empty ones count. */
static size_t split(char *text, char *fields[], size_t n)
{
    size_t got = 0;

    while (got < n) {
        char *end = strchr(text, ',');

        fields[got++] = text;
        if (end == NULL) {
            break;
        }
        *end = '\0';
        text = end + 1;
    }
    for (size_t i = 0; i < got; i++) {
        size_t len = strlen(fields[i]);

        if (len >= 2U && fields[i][0] == '"' && fields[i][len - 1U] == '"') {
            fields[i][len - 1U] = '\0';
            fields[i]++;
        }
    }
    return got;
}

static const char *after(const char *line, const char *start)
{
    const size_t len = strlen(start);

    return strncmp(line, start, len) == 0 ? &line[len] : NULL;
}

static bool number(const char *s, int base, long *value)
{
    char *end;

    *value = strtol(s, &end, base);
    return end != s && *end == '\0';
}

/* "+CEREG: 1,"1A2B","0100ABCD",8" by itself; and the answer to a question,
 * with the mode first and a refusal's cause last:
 * "+CEREG: 2,3,"1A2B","0100ABCD",8,0,15". 2G's has one field more. */
static void on_registration(ref_modem_t *d, bool is_2g, char *text)
{
    const bool answer = text[0] != '\0' && text[1] == ',' && text[2] >= '0' && text[2] <= '9';
    const size_t cause_at = is_2g ? 6U : 5U;    /* the kind of the cause, then the cause */
    char *f[8];
    const size_t n = split(text, f, 8);
    const size_t first = answer ? 1U : 0U;
    long stat;
    long value;
    bool registered;

    if (n <= first || !number(f[first], 10, &stat)) {
        return;
    }
    registered = stat == 1 || stat == 5;
    if (is_2g) {
        d->by_2g = registered;
    } else {
        d->by_4g = registered;
    }
    if (registered) {
        d->now.roaming = stat == 5;
        if (n > first + 2U && number(f[first + 2U], 16, &value)) {
            d->now.cell = (uint32_t)value;
        }
        d->refused = false;
    }
    if (!answer) {
        if (registered) {
            d->to_ask |= BIT(NETWORK) | BIT(DATA);
            tell(d);
        } else {
            /* Lost, or only moved to the other technology: ask both before
             * telling (on_done()). The levels then say whether there is a
             * network at all. */
            d->to_ask |= REGISTRATION | BIT(LEVELS);
            d->refused = d->refused || stat == 3;
        }
        return;
    }
    if (d->refused && stat == 3) {
        const bool its_own = n > first + cause_at && number(f[first + cause_at - 1U], 10, &value) && value == 0;

        d->refused = false;
        value = 0;
        if (its_own && (!number(f[first + cause_at], 10, &value) || value < 0 || value > 255)) {
            value = 0;
        }
        tell(d);
        iotc_health_modem_refused(d->part, IOTC_HEALTH_LAYER_NETWORK, (uint8_t)value);
    }
}

/* The data connection: "PDN DEACT 1", "NW DEACT "IP","10.0.0.2",1", "NW DETACH", "PDN ACT 1". */
static void on_data(ref_modem_t *d, const char *text)
{
    const size_t len = strlen(text);
    const bool ours = len > 0U && text[len - 1U] == '0' + CID && (len < 2U || text[len - 2U] < '0' || text[len - 2U] > '9');

    if (strstr(text, "DETACH") != NULL) {       /* all of them end, and nothing else says so */
        d->now.data = false;
        d->to_ask |= REGISTRATION;
        tell(d);
    } else if (strstr(text, "DEACT") != NULL && ours) {
        d->now.data = false;                    /* why, this modem doesn't tell */
        tell(d);
    } else if (strstr(text, "PDN ACT") != NULL && ours) {
        d->now.data = true;
        d->to_ask |= BIT(ADDRESS);
        tell(d);
    }
}

/* "1,1": the ID, and whether it is open. */
static void on_connections(ref_modem_t *d, char *text)
{
    char *f[2];
    long id;
    long open;

    if (split(text, f, 2) == 2U && number(f[0], 10, &id) && id == CID && number(f[1], 10, &open)) {
        if (open == 1 && !d->now.data) {
            d->to_ask |= BIT(ADDRESS);
        }
        d->now.data = open == 1;
        tell(d);
    }
}

/* "1,10.76.51.180": only its kind is kept, never the address (HLT-9). */
static void on_address(ref_modem_t *d, const char *text)
{
    unsigned int id;
    unsigned int a;
    unsigned int b;

    if (strchr(text, ':') != NULL) {
        d->now.address = IOTC_HEALTH_ADDRESS_IPV6;
    } else if (sscanf(text, "%u,%u.%u.", &id, &a, &b) == 3 && id == CID) {   /* NOLINT(cert-err34-c): three numbers or none */
        const bool own = a == 10U || (a == 172U && b >= 16U && b < 32U) || (a == 192U && b == 168U) ||
                         (a == 100U && b >= 64U && b < 128U);

        d->now.address = own ? IOTC_HEALTH_ADDRESS_PRIVATE : IOTC_HEALTH_ADDRESS_PUBLIC;
    } else {
        return;
    }
    tell(d);
}

/* ""eMTC","24405","LTE BAND 20",6400" */
static void on_network(ref_modem_t *d, char *text)
{
    char *f[4];
    long band;

    if (split(text, f, 4) < 3U) {
        return;     /* "No Service" */
    }
    if (strcmp(f[0], "eMTC") == 0) {
        d->now.tech = IOTC_HEALTH_TECH_LTE_M;
    } else if (strcmp(f[0], "NBIoT") == 0) {
        d->now.tech = IOTC_HEALTH_TECH_NB_IOT;
    } else {
        d->now.tech = IOTC_HEALTH_TECH_GSM;     /* GSM, GPRS, EDGE */
    }
    (void)snprintf(d->now.operator_code, sizeof(d->now.operator_code), "%s", f[1]);
    d->band = 0;
    if (after(f[2], "LTE BAND ") != NULL && number(after(f[2], "LTE BAND "), 10, &band) && band > 0 && band <= 1024) {
        d->band = (uint16_t)band;
    }
    tell(d);
}

/* ""eMTC",-52,-81,195,-10": the SINR in fifths of a dB, from -20. */
static void on_levels(ref_modem_t *d, char *text)
{
    iotc_health_signal_t s = { IOTC_HEALTH_UNKNOWN, IOTC_HEALTH_UNKNOWN, IOTC_HEALTH_UNKNOWN, IOTC_HEALTH_UNKNOWN,
                               d->band, -1, -1 };
    char *f[5];
    const size_t n = split(text, f, 5);
    long rssi;
    long rsrp;
    long sinr;
    long rsrq;

    if (strcmp(f[0], "NOSERVICE") == 0) {
        iotc_health_modem_signal(d->part, NULL);
    } else if (n == 5U && number(f[2], 10, &rsrp) && number(f[3], 10, &sinr) && number(f[4], 10, &rsrq)) {
        s.rsrp_dbm = (int16_t)rsrp;
        s.sinr_db = (int16_t)(sinr / 5 - 20);
        s.rsrq_db = (int16_t)rsrq;
        iotc_health_modem_signal(d->part, &s);
    } else if (n == 2U && number(f[1], 10, &rssi)) {    /* 2G */
        s.rssi_dbm = (int16_t)rssi;
        iotc_health_modem_signal(d->part, &s);
    }
}

/* It has forgotten what it was to tell. Counted once: a port that goes and
 * "RDY" may both say it, and the first start isn't one. */
void ref_modem_gone(ref_modem_t *d)
{
    if (d->heard) {
        iotc_health_modem_restarted(d->part);
    }
    ref_modem_start(d, d->part, d->signal_s);
}

void ref_modem_line(ref_modem_t *d, const char *line)
{
    char text[96];
    const char *rest = strchr(line, ' ');

    (void)snprintf(text, sizeof(text), "%s", rest != NULL ? rest + 1 : "");
    if (strcmp(line, "RDY") == 0) {
        ref_modem_gone(d);
    } else if (strcmp(line, "OK") == 0 || strcmp(line, "ERROR") == 0 || after(line, "+CME ERROR:") != NULL) {
        d->heard = true;
        on_done(d);
    } else if (after(line, "+CEREG: ") != NULL) {
        on_registration(d, false, text);
    } else if (after(line, "+CGREG: ") != NULL) {
        on_registration(d, true, text);
    } else if (after(line, "+CGEV: ") != NULL) {
        on_data(d, text);
    } else if (after(line, "+CGACT: ") != NULL) {
        on_connections(d, text);
    } else if (after(line, "+CGPADDR: ") != NULL) {
        on_address(d, text);
    } else if (after(line, "+QNWINFO: ") != NULL) {
        on_network(d, text);
    } else if (after(line, "+QCSQ: ") != NULL) {
        on_levels(d, text);
    }
}
