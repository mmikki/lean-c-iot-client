/*
 * The health report's part about the modem (HLT-6): what the driver tells,
 * from any task, the counts and times that come of it, and its text.
 * docs/api-design.md, section 49.
 */
#include <string.h>

#include "health_private.h"
#include "iotc/iotc_health_modem.h"
#include "iotc_pal.h"

/* The contract's layers, the lowest first, but for the last: a modem that
 * started anew is below them all. */
#define LAYER_RADIO 0U
#define LAYER_NETWORK 1U
#define LAYER_PDP 2U
#define LAYER_MODEM 3U
#define LAYER_NONE 4U

#define LEVEL_MIN (-200)            /* the contract's */
#define LEVEL_MAX 100

static void lock(const iotc_health_modem_t *m)
{
    pal_lock(iotc_module_pal(m->h->c));
}

/* wake: something began or ended, and its time is the loop's to give. */
static void unlock(const iotc_health_modem_t *m, bool wake)
{
    pal_unlock(iotc_module_pal(m->h->c));
    if (wake) {
        pal_wake(iotc_module_pal(m->h->c));
    }
}

/* --- From any task: under the lock ---------------------------------------------- */

/* A ninth different cause isn't counted. */
static void count_cause(iotc_health_causes_t *t, uint8_t cause)
{
    for (size_t i = 0; cause != 0U && i < IOTC_HEALTH_CAUSES; i++) {
        if (t->n[i] == 0U || t->cause[i] == cause) {
            t->cause[i] = cause;
            t->n[i]++;
            return;
        }
    }
}

/* The last loss's layer is the lowest that failed. A cause belongs to the
 * layer that gave it: the same number means something else in another. */
static void lower(iotc_health_modem_t *m)
{
    uint8_t layer = LAYER_PDP;

    if (!m->now.registered) {
        layer = (uint8_t)(m->no_network ? LAYER_RADIO : LAYER_NETWORK);
    }
    if (m->down && !m->loss.final && layer < m->loss.layer) {
        m->loss.layer = layer;
        m->loss.cause = 0;
    }
}

static uint8_t tech_now(const iotc_health_modem_t *m)
{
    return m->now.registered && m->now.tech <= IOTC_HEALTH_TECH_NR ? (uint8_t)m->now.tech : 0U;
}

/* After each change of m->now. Returns whether the loop has a time to give. */
static bool follow(iotc_health_modem_t *m, bool asked)
{
    const bool up = m->now.registered && m->now.data;
    const bool news = up != m->up || tech_now(m) != m->tech_timed;

    if (m->up && !up) {
        m->down = !asked;
        if (!asked) {
            memset(&m->loss, 0, sizeof(m->loss));
            m->loss.any = true;
            m->loss.layer = LAYER_NONE;
            m->loss.rsrp_dbm = m->signal.rsrp_dbm;
            m->loss.sinr_db = m->signal.sinr_db;
            m->lost_new = true;
        }
    } else if (!m->up && up) {
        m->back_new = true;
    }
    m->up = up;
    if (!m->h->link.said) {
        iotc_health_link_now(m->h, IOTC_HEALTH_LINK_CELLULAR, up, asked);
    }
    return news;
}

void iotc_health_modem_state(iotc_health_modem_t *m, const iotc_health_modem_state_t *now)
{
    bool ended;
    bool news;

    lock(m);
    ended = m->now.data && !now->data && !now->asked;
    m->registrations_lost += m->now.registered && !now->registered && !now->asked ? 1U : 0U;
    m->pdp_drops += ended ? 1U : 0U;
    m->cell_changes += m->now.cell != 0U && now->cell != 0U && now->cell != m->now.cell ? 1U : 0U;
    m->no_cause = !now->data && (ended || m->no_cause);
    {
        const uint32_t cell = now->cell != 0U ? now->cell : m->now.cell;   /* kept while there is none */

        m->now = *now;
        m->now.cell = cell;
    }
    m->no_network = m->no_network && !now->registered;
    m->given = true;
    news = follow(m, now->asked);
    lower(m);
    if (m->no_cause && now->cause != 0U) {
        m->no_cause = false;
        count_cause(&m->pdp_causes, now->cause);
        if (m->down && m->loss.layer == LAYER_PDP) {
            m->loss.cause = now->cause;
        }
    }
    unlock(m, news);
}

void iotc_health_modem_refused(iotc_health_modem_t *m, iotc_health_layer_t layer, uint8_t cause)
{
    lock(m);
    m->given = true;
    if (layer == IOTC_HEALTH_LAYER_NETWORK) {
        count_cause(&m->rejects, cause);
        if (m->down && m->loss.layer == LAYER_NETWORK && m->loss.cause == 0U) {
            m->loss.cause = cause;   /* the network's own reason for the loss */
        }
    } else {
        m->pdp_failures++;
        count_cause(&m->pdp_causes, cause);
    }
    unlock(m, false);
}

/* Counted as nothing else: neither the registration nor the data
 * connection was lost by a fault of its own. During an outage it is the
 * cure, not the cause: the layer stays as it was. */
void iotc_health_modem_restarted(iotc_health_modem_t *m)
{
    bool was_up;
    bool news;

    lock(m);
    was_up = m->up;
    m->given = true;
    m->resets++;
    m->now.registered = false;
    m->now.data = false;
    m->no_cause = false;
    m->no_network = false;
    m->fresh = false;
    m->renewed = false;
    m->tx.last = 0;
    m->rx.last = 0;
    news = follow(m, false);
    m->loss.layer = was_up ? LAYER_MODEM : m->loss.layer;
    m->loss.final = m->down;
    unlock(m, news);
}

void iotc_health_modem_signal(iotc_health_modem_t *m, const iotc_health_signal_t *s)
{
    lock(m);
    m->given = true;
    m->no_network = s == NULL;
    m->fresh = s != NULL;
    m->renewed = s != NULL;
    if (s != NULL) {
        m->signal = *s;
        if (s->sinr_db != IOTC_HEALTH_UNKNOWN && (m->sinr_min == IOTC_HEALTH_UNKNOWN || s->sinr_db < m->sinr_min)) {
            m->sinr_min = s->sinr_db;
        }
    }
    lower(m);
    unlock(m, false);
}

/* In kilobytes of 1,000, with 32 bits: no 64-bit division on a small device. */
static void add_bytes(iotc_health_bytes_t *b, bool known, uint32_t now)
{
    if (known) {
        const uint32_t more = now >= b->last ? now - b->last : now;

        b->rest += more % 1000U;
        b->kb += more / 1000U + b->rest / 1000U;
        b->rest %= 1000U;
    }
    b->last = now;
}

void iotc_health_modem_data(iotc_health_modem_t *m, uint32_t tx_bytes, uint32_t rx_bytes)
{
    lock(m);
    m->given = true;
    add_bytes(&m->tx, m->bytes_known, tx_bytes);
    add_bytes(&m->rx, m->bytes_known, rx_bytes);
    m->bytes_known = true;
    unlock(m, false);
}

/* --- In the loop ------------------------------------------------------------------- */

/* Under the lock, at each step and before each report: what began or ended
 * since the last gets its time. */
static void give_times(void *part)
{
    iotc_health_modem_t *m = part;
    const uint32_t now = m->h->uptime_s;

    m->tech_s[m->tech_timed] += now - m->timed_s;   /* [0]: none, and never told */
    m->timed_s = now;
    m->tech_timed = tech_now(m);
    if (m->back_new && !m->up) {
        m->up_at_s = now;               /* back, and lost again since */
    }
    if (m->lost_new) {
        m->lost_at_s = now;
        m->loss.lasted_s = now - m->up_at_s;
    }
    if (m->back_new && m->up) {
        if (m->down) {
            m->down = false;
            m->loss.ended = true;
            m->loss.down_s = now - m->lost_at_s;
        }
        m->up_at_s = now;
    }
    m->lost_new = false;
    m->back_new = false;
}

static void arrived(void *part)
{
    iotc_health_modem_t *m = part;

    m->sinr_min_told = IOTC_HEALTH_UNKNOWN;
    m->fresh = m->renewed;
}

/* --- Its text ------------------------------------------------------------------------ */

/* The contract's names, in the order of iotc_health_tech_t. */
static const char *const tech_names[] = { NULL, "gsm", "lte_m", "nb_iot", "lte", "umts", "nr" };

static void write_level(iotc_json_writer_t *w, const char *key, int16_t level)
{
    if (level >= LEVEL_MIN && level <= LEVEL_MAX) {   /* else not known, or nonsense */
        iotc_json_i32(w, key, level);
    }
}

static bool operator_ok(const char *code)
{
    size_t n = 0;

    while (n < sizeof(((iotc_health_modem_state_t *)0)->operator_code) && code[n] >= '0' && code[n] <= '9') {
        n++;
    }
    return (n == 5U || n == 6U) && code[n] == '\0';
}

static void write_signal(iotc_json_writer_t *w, const iotc_health_signal_t *s)
{
    if (s->band >= 1U && s->band <= 1024U) {
        iotc_json_u32(w, "band", s->band);
    }
    write_level(w, "rsrp_dbm", s->rsrp_dbm);
    write_level(w, "rsrq_db", s->rsrq_db);
    write_level(w, "sinr_db", s->sinr_db);
    write_level(w, "rssi_dbm", s->rssi_dbm);
    if (s->ber_class >= 0 && s->ber_class <= 7) {
        iotc_json_u32(w, "ber_class", (uint32_t)s->ber_class);
    }
    if (s->repeat_level >= 0 && s->repeat_level <= 3) {
        iotc_json_u32(w, "repeat_level", (uint32_t)s->repeat_level);
    }
}

/* What is always told: its state, the levels if they are new, and the counters. */
static void write_basics(iotc_json_writer_t *w, const iotc_health_modem_t *m)
{
    static const char *const addresses[] = { NULL, "public", "private", "ipv6" };

    if (tech_now(m) != 0U) {
        iotc_json_str(w, "tech", tech_names[tech_now(m)]);
    }
    if (m->now.registered) {
        if (operator_ok(m->now.operator_code)) {
            iotc_json_str(w, "operator", m->now.operator_code);
        }
        iotc_json_bool(w, "roaming", m->now.roaming);
    }
    if (m->fresh) {
        write_signal(w, &m->signal);
    }
    write_level(w, "sinr_min_db", m->sinr_min_told);
    iotc_json_u32(w, "registrations_lost", m->registrations_lost);
    iotc_json_u32(w, "pdp_drops", m->pdp_drops);
    iotc_json_u32(w, "pdp_failures", m->pdp_failures);
    if (m->now.address != IOTC_HEALTH_ADDRESS_UNKNOWN && m->now.address <= IOTC_HEALTH_ADDRESS_IPV6) {
        iotc_json_str(w, "pdp_address", addresses[m->now.address]);
    }
    iotc_json_u32(w, "cell_changes", m->cell_changes);
    iotc_json_u32(w, "modem_resets", m->resets);
    if (m->bytes_known) {
        iotc_json_u32(w, "tx_kb", m->tx.kb);
        iotc_json_u32(w, "rx_kb", m->rx.kb);
    }
}

static void write_loss(iotc_json_writer_t *w, const iotc_health_modem_t *m)
{
    static const char *const layers[] = { "radio", "network", "pdp", "modem" };

    if (!m->loss.any) {
        return;
    }
    iotc_json_obj(w, "last_loss");
    iotc_json_str(w, "layer", layers[m->loss.layer]);
    if (m->loss.cause != 0U) {
        iotc_json_u32(w, "cause", m->loss.cause);
    }
    iotc_json_u32(w, "lasted_s", m->loss.lasted_s);
    if (m->loss.ended) {
        iotc_json_u32(w, "down_s", m->loss.down_s);
    }
    write_level(w, "rsrp_dbm", m->loss.rsrp_dbm);
    write_level(w, "sinr_db", m->loss.sinr_db);
    iotc_json_end(w);
}

static void write_causes(iotc_json_writer_t *w, const char *key, const iotc_health_causes_t *t)
{
    if (t->n[0] == 0U) {
        return;
    }
    iotc_json_obj(w, key);
    for (size_t i = 0; i < IOTC_HEALTH_CAUSES && t->n[i] != 0U; i++) {
        char number[4];
        size_t at = sizeof(number) - 1U;
        uint8_t left = t->cause[i];

        number[at] = '\0';
        do {
            at--;
            number[at] = (char)('0' + left % 10U);
            left /= 10U;
        } while (left != 0U);
        iotc_json_u32(w, &number[at], t->n[i]);
    }
    iotc_json_end(w);
}

static void write_rejects(iotc_json_writer_t *w, const iotc_health_modem_t *m)
{
    write_causes(w, "rejects", &m->rejects);
}

static void write_pdp_causes(iotc_json_writer_t *w, const iotc_health_modem_t *m)
{
    write_causes(w, "pdp_causes", &m->pdp_causes);
}

static void write_tech_s(iotc_json_writer_t *w, const iotc_health_modem_t *m)
{
    const iotc_json_writer_t before = *w;

    iotc_json_obj(w, "tech_s");
    for (size_t i = 1; i <= IOTC_HEALTH_TECH_NR; i++) {
        if (m->tech_s[i] != 0U) {
            iotc_json_u32(w, tech_names[i], m->tech_s[i]);
        }
    }
    if (iotc_json_empty(w)) {
        *w = before;
        return;
    }
    iotc_json_end(w);
}

/* An iotc_health_section_t's. What grows with the trouble goes last, group
 * by group, as far as there is room: a modem in trouble mustn't lose its
 * whole part for it (49.7). */
static iotc_status_t write_modem(iotc_json_writer_t *w, void *part)
{
    static const struct {
        const char *name;
        void (*write)(iotc_json_writer_t *w, const iotc_health_modem_t *m);
    } groups[] = {
        { "last_loss", write_loss },
        { "rejects", write_rejects },
        { "pdp_causes", write_pdp_causes },
        { "tech_s", write_tech_s },
    };
    iotc_health_modem_t *live = part;
    iotc_health_modem_t m;

    lock(live);
    give_times(live);
    if (live->sinr_min != IOTC_HEALTH_UNKNOWN &&
        (live->sinr_min_told == IOTC_HEALTH_UNKNOWN || live->sinr_min < live->sinr_min_told)) {
        live->sinr_min_told = live->sinr_min;
    }
    live->sinr_min = IOTC_HEALTH_UNKNOWN;
    live->renewed = false;
    m = *live;
    unlock(live, false);
    if (!m.given) {
        return IOTC_OK;
    }
    write_basics(w, &m);
    for (size_t i = 0; i < sizeof(groups) / sizeof(groups[0]) && iotc_json_status(w) == IOTC_OK; i++) {
        const iotc_json_writer_t before = *w;
        iotc_json_writer_t closed;

        groups[i].write(w, &m);
        closed = *w;   /* the part's end has to fit after it too */
        iotc_json_end(&closed);
        if (iotc_json_status(&closed) != IOTC_OK) {
            *w = before;
            iotc_health_left_out(m.h, groups[i].name);
        }
    }
    return IOTC_OK;
}

/* --- Starting --------------------------------------------------------------------------- */

iotc_status_t iotc_health_modem_init(iotc_health_modem_t *m, iotc_health_t *h)
{
    static const iotc_health_part_t part = { write_modem, give_times, arrived };

    if (m == NULL || h == NULL) {
        return IOTC_E_ARG;
    }
    if (h->c == NULL || h->modem != NULL) {
        return IOTC_E_STATE;
    }
    memset(m, 0, sizeof(*m));
    m->h = h;
    m->signal.rsrp_dbm = IOTC_HEALTH_UNKNOWN;
    m->signal.sinr_db = IOTC_HEALTH_UNKNOWN;
    m->sinr_min = IOTC_HEALTH_UNKNOWN;
    m->sinr_min_told = IOTC_HEALTH_UNKNOWN;
    h->modem = m;
    h->modem_part = &part;
    return IOTC_OK;
}
