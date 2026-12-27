/*
 * The health report's text (HLT-1, HLT-7): the client's part, the work, the
 * problems, the connection, the platform's part, the modem's (modem.c) and
 * the application's sections, in that order, so what matters most is the
 * last to be left out. docs/api-design.md, sections 48.8 and 49.7.
 */
#include <string.h>

#include "health_private.h"
#include "iotc_pal.h"

static const char *const reserved[] = { "v",   "uptime_s", "interval_s", "client",   "platform",
                                        "app", "problems", "link",       "cellular", "wifi" };

bool iotc_health_reserved(const char *name)
{
    for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); i++) {
        if (strcmp(name, reserved[i]) == 0) {
            return true;
        }
    }
    return false;
}

void iotc_health_left_out(const iotc_health_t *h, const char *part)
{
    if (IOTC_LOG_ON(IOTC_LOG_WARN)) {
        const iotc_log_field_t f[1] = { IOTC_F_STR(IOTC_KEY_SECTION, part) };

        iotc_log(h->c, IOTC_LOG_WARN, IOTC_LOG_HEALTH_LEFT_OUT, f, 1);
    }
}

/* --- The client's part (HLT-3) ------------------------------------------------ */

/* The log contract's names of iotc_reason_t, which the schema's are: from
 * the one list. The values of other vocabularies compile to nothing. */
static const char *reason_name(uint32_t reason)
{
#define REASON_(vocab, value, name) \
    if ((vocab) == IOTC_VOCAB_REASON && reason == (value)) { \
        return (name); \
    }
    IOTC_LOG_VALUES(REASON_)
#undef REASON_
    return NULL;
}

/* The peaks since the last acknowledged report: those of one that didn't
 * arrive are still in h->peaks. */
static void take_peaks(iotc_health_t *h)
{
    iotc_peaks_t *all = &h->peaks;
    iotc_peaks_t p;

    iotc_peaks_take(h->c, &p);
    if (all->rtt_min_ms == 0U || (p.rtt_min_ms != 0U && p.rtt_min_ms < all->rtt_min_ms)) {
        all->rtt_min_ms = p.rtt_min_ms;   /* 0: not measured */
    }
    all->rtt_max_ms = p.rtt_max_ms > all->rtt_max_ms ? p.rtt_max_ms : all->rtt_max_ms;
    all->ack_max_ms = p.ack_max_ms > all->ack_max_ms ? p.ack_max_ms : all->ack_max_ms;
    all->longest_step_us = p.longest_step_us > all->longest_step_us ? p.longest_step_us : all->longest_step_us;
}

static void write_client(iotc_health_t *h, iotc_json_writer_t *w)
{
    iotc_stats_t s;

    iotc_stats(h->c, &s);
    take_peaks(h);
    iotc_json_obj(w, "client");
    iotc_json_u32(w, "connects", s.connects);
    iotc_json_u32(w, "connect_failures", s.connect_failures);
    iotc_json_obj(w, "ended");
    for (uint32_t i = 1; i < IOTC_REASONS; i++) {   /* 0: none, which ends nothing */
        const char *name = s.ended[i] != 0U ? reason_name(i) : NULL;

        if (name != NULL) {
            iotc_json_u32(w, name, s.ended[i]);
        }
    }
    iotc_json_end(w);
    iotc_json_u32(w, "connected_s", s.connected_s);
    iotc_json_u32(w, "published", s.published);
    iotc_json_u32(w, "not_published", s.not_published);
    iotc_json_u32(w, "received", s.received);
    iotc_json_u32(w, "dropped", s.dropped);
    iotc_json_u32(w, "gated", s.gated);
    if (h->peaks.rtt_max_ms != 0U) {
        iotc_json_u32(w, "rtt_min_ms", h->peaks.rtt_min_ms);
        iotc_json_u32(w, "rtt_max_ms", h->peaks.rtt_max_ms);
    }
    if (h->peaks.ack_max_ms != 0U) {
        iotc_json_u32(w, "ack_max_ms", h->peaks.ack_max_ms);
    }
    iotc_json_u32(w, "longest_step_us", h->peaks.longest_step_us);
    iotc_json_end(w);
}

/* --- Problems (HLT-4) ------------------------------------------------------------- */

static void write_problem(const iotc_health_t *h, iotc_json_writer_t *w, const iotc_health_item_t *p)
{
    iotc_json_obj(w, NULL);
    iotc_json_str(w, "code", p->code);
    /* One that began or ended during this very step has no time yet. */
    iotc_json_u32(w, "since_s", p->begun ? 0U : h->uptime_s - p->since_s);
    if (p->count > 1U) {
        iotc_json_u32(w, "count", p->count);
    }
    if (!p->active) {
        iotc_json_u32(w, "ended_s", p->over ? 0U : h->uptime_s - p->ended_s);
    }
    iotc_json_end(w);
}

/* The problems, copied under the lock: another task may change one while
 * they are written, and then it isn't told. */
static void write_problems(iotc_health_t *h, iotc_json_writer_t *w, const iotc_health_item_t *items)
{
    bool all = true;

    iotc_json_arr(w, "problems");
    for (size_t i = 0; i < IOTC_HEALTH_PROBLEMS; i++) {
        const iotc_json_writer_t before = *w;
        iotc_json_writer_t closed;

        if (items[i].code == NULL) {
            continue;
        }
        write_problem(h, w, &items[i]);
        closed = *w;   /* the list's end has to fit after it too */
        iotc_json_end(&closed);
        if (iotc_json_status(&closed) != IOTC_OK) {
            *w = before;
            all = false;
            pal_lock(iotc_module_pal(h->c));
            h->problems[i].told = false;
            pal_unlock(iotc_module_pal(h->c));
        }
    }
    iotc_json_end(w);
    if (!all) {
        iotc_health_left_out(h, "problems");
    }
}

/* --- The parts that others write ----------------------------------------------------- */

static iotc_status_t write_platform(iotc_json_writer_t *w, void *ctx)
{
    const iotc_health_t *h = ctx;

    return pal_health(iotc_module_pal(h->c), w);
}

/* The connection (HLT-6). Nothing if nobody has said what it is. */
static iotc_status_t write_link(iotc_json_writer_t *w, void *ctx)
{
    static const char *const types[] = { "other", "ethernet", "cellular", "wifi", "other" };
    iotc_health_t *h = ctx;
    uint32_t segments = 0;
    uint32_t resent = 0;
    uint32_t type;
    uint32_t downs;
    uint32_t down_s;
    uint32_t switches;

    pal_lock(iotc_module_pal(h->c));
    iotc_health_link_times(h);
    type = h->link.type;
    downs = h->link.downs;
    down_s = h->link.down_s + (h->link.down ? h->uptime_s - h->link.since_s : 0U);
    switches = h->link.switches;
    pal_unlock(iotc_module_pal(h->c));
    if (type == 0U) {
        return IOTC_OK;
    }
    iotc_json_str(w, "type", types[type <= IOTC_HEALTH_LINK_OTHER ? type : IOTC_HEALTH_LINK_OTHER]);
    iotc_json_u32(w, "downs", downs);
    iotc_json_u32(w, "down_s", down_s);
    if (pal_segments(iotc_module_pal(h->c), &segments, &resent) == IOTC_OK) {
        iotc_json_u32(w, "segments", segments);
        iotc_json_u32(w, "resent", resent);
    }
    if (switches != 0U) {
        iotc_json_u32(w, "switches", switches);
    }
    return IOTC_OK;
}

static void write_part(const iotc_health_t *h, iotc_json_writer_t *w, const iotc_health_section_t *s)
{
    const iotc_json_writer_t before = *w;
    iotc_status_t status;
    bool empty;

    iotc_json_obj(w, s->name);
    status = s->write(w, s->ctx);
    empty = iotc_json_empty(w);
    if (status == IOTC_OK && !empty && w->depth == before.depth + 1U) {   /* it closed what it opened */
        iotc_json_end(w);
        if (iotc_json_status(w) == IOTC_OK) {
            return;
        }
    }
    if (status != IOTC_OK || !empty || iotc_json_status(w) != IOTC_OK) {
        iotc_health_left_out(h, s->name);
    }
    *w = before;
}

size_t iotc_health_write(iotc_health_t *h)
{
    const iotc_health_section_t link = { "link", write_link, h };
    const iotc_health_section_t platform = { "platform", write_platform, h };
    iotc_health_item_t items[IOTC_HEALTH_PROBLEMS];
    iotc_json_writer_t w;
    uint32_t expected;
    uint32_t done;
    size_t len = 0;
    bool work;

    pal_lock(iotc_module_pal(h->c));
    memcpy(items, h->problems, sizeof(items));
    for (size_t i = 0; i < IOTC_HEALTH_PROBLEMS; i++) {
        h->problems[i].told = true;
    }
    h->quiet = !h->changed;
    h->changed = false;
    work = h->work_given;
    expected = h->expected;
    done = h->done;
    pal_unlock(iotc_module_pal(h->c));

    iotc_json_begin(&w, h->payload, sizeof(h->payload));
    iotc_json_u32(&w, "v", 1U);
    iotc_json_u32(&w, "uptime_s", h->uptime_s);
    iotc_json_u32(&w, "interval_s", h->interval_s);
    write_client(h, &w);
    if (work) {
        iotc_json_obj(&w, "app");
        iotc_json_u32(&w, "expected", expected);
        iotc_json_u32(&w, "done", done);
        iotc_json_end(&w);
    }
    write_problems(h, &w, items);
    write_part(h, &w, &link);
    write_part(h, &w, &platform);
    if (h->modem_part != NULL) {
        const iotc_health_section_t modem = { "cellular", h->modem_part->write, h->modem };

        write_part(h, &w, &modem);
    }
    for (size_t i = 0; i < h->cfg.n_sections; i++) {
        write_part(h, &w, &h->cfg.sections[i]);
    }
    (void)iotc_json_finish(&w, &len);   /* fits: IOTC_HEALTH_PAYLOAD_MAX's least, iotc_health.h */
    return len;
}
