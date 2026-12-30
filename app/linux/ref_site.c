/* A site gateway's domains: ref_site.h. */
#include "ref_site.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "recon_cbor.h"
#include "small_file.h"

#define NAME_MAX_LEN 64U        /* a serial number's, as api/schemas/common.schema.json */
#define GATEWAYS_MAX 8U
#define TOPICS_MAX 64U
#define FILTER_MAX_LEN 256U
#define WAIT_MAX_MS 3600000U
#define UNTIL_MAX 9007199254740991U     /* 2^53 - 1: exact in every JSON reader */
#define CBOR_TRUE 0xf5U

/* --- Reading ------------------------------------------------------------------ */

static bool is_empty(const uint8_t *content, size_t len)
{
    return len == 1U && content[0] == 0xa0U;
}

/* A map whose keys are all in known, n of them: false otherwise. */
static bool only(recon_span_t map, const char *const known[], size_t n)
{
    uint64_t pairs = 0;
    uint64_t found = 0;
    recon_span_t v;

    if (!recon_cbor_map(map, &pairs, &v)) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        found += recon_cbor_get(map, known[i], &v) ? 1U : 0U;
    }
    return found == pairs;   /* a deterministic map has no key twice */
}

static bool equals(recon_span_t name, const char *s)
{
    return name.len == strlen(s) && memcmp(name.p, s, name.len) == 0;
}

/* A serial number, which is a level of a topic. */
static bool name_ok(recon_span_t name)
{
    if (name.len == 0U || name.len > NAME_MAX_LEN) {
        return false;
    }
    for (size_t i = 0; i < name.len; i++) {
        const char c = (char)name.p[i];

        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
              c == ':' || c == '-')) {
            return false;
        }
    }
    return true;
}

/* --- The list ---------------------------------------------------------------------- */

/* Whether map has name among its keys. */
static bool has(recon_span_t map, recon_span_t name)
{
    uint64_t pairs = 0;
    recon_span_t at;
    recon_span_t key;

    if (!recon_cbor_map(map, &pairs, &at)) {
        return false;
    }
    for (uint64_t i = 0; i < pairs; i++) {
        if (recon_cbor_bytes(at, RECON_CBOR_TSTR, &key) && key.len == name.len &&
            memcmp(key.p, name.p, name.len) == 0) {
            return true;
        }
        if (!recon_cbor_next(&at) || !recon_cbor_next(&at)) {
            return false;
        }
    }
    return false;
}

/* Every key a serial number, none of them "site", which stands for the site
 * itself in topics, nor in other; every value a map that has nothing but,
 * with released, "released": true. */
static bool members_ok(uint64_t pairs, recon_span_t at, bool released, const recon_span_t *other)
{
    static const char *const known[] = { "released" };
    recon_span_t name;
    recon_span_t v;

    for (uint64_t i = 0; i < pairs; i++) {
        if (!recon_cbor_bytes(at, RECON_CBOR_TSTR, &name) || !name_ok(name) || equals(name, "site") ||
            (other != NULL && has(*other, name))) {
            return false;
        }
        if (!recon_cbor_next(&at) || !only(at, known, released ? 1U : 0U) ||
            (recon_cbor_get(at, "released", &v) && v.p[0] != CBOR_TRUE)) {
            return false;
        }
        (void)recon_cbor_next(&at);
    }
    return true;
}

bool ref_site_list_ok(const uint8_t *content, size_t len, const char *own)
{
    static const char *const known[] = { "site", "gateways", "devices" };
    const recon_span_t map = { content, len };
    const recon_span_t me = { (const uint8_t *)own, strlen(own) };
    recon_span_t site;
    recon_span_t gateways;
    recon_span_t devices;
    recon_span_t first;
    uint64_t n = 0;

    if (is_empty(content, len)) {
        return true;
    }
    if (!only(map, known, 3) || !recon_cbor_get(map, "site", &site) || !recon_cbor_get(map, "gateways", &gateways) ||
        !recon_cbor_get(map, "devices", &devices)) {
        return false;
    }
    if (!recon_cbor_bytes(site, RECON_CBOR_TSTR, &site) || !name_ok(site)) {
        return false;
    }
    if (!recon_cbor_map(gateways, &n, &first) || n == 0U || n > GATEWAYS_MAX ||
        !members_ok(n, first, false, NULL) || !has(gateways, me)) {
        return false;   /* without its own name, it is another site's list */
    }
    return recon_cbor_map(devices, &n, &first) && members_ok(n, first, true, &gateways);
}

/* --- The readings ------------------------------------------------------------------- */

/* The level at *p, before end: its length, and *p after it and its '/'. */
static size_t level(const char **p, const char *end)
{
    const char *const slash = memchr(*p, '/', (size_t)(end - *p));
    const size_t n = (size_t)((slash != NULL ? slash : end) - *p);

    *p += n + 1U;
    return n;
}

/* Two levels or more: a serial number or '+', and the rest, each '+' or
 * without wildcards, and '#' only last. */
static bool filter_ok(recon_span_t f)
{
    const char *p = (const char *)f.p;
    const char *const end = p + f.len;
    size_t levels = 0;

    if (f.len == 0U || f.len > FILTER_MAX_LEN) {
        return false;
    }
    while (p <= end) {
        const char *const at = p;
        const size_t n = level(&p, end);
        const recon_span_t name = { (const uint8_t *)at, n };

        if (n == 0U) {
            return false;
        }
        if (levels++ == 0U) {
            if (!equals(name, "+") && !name_ok(name)) {
                return false;
            }
        } else if (equals(name, "#")) {
            return p > end;
        } else if (!equals(name, "+")) {
            for (size_t i = 0; i < n; i++) {
                if (at[i] == '+' || at[i] == '#' || (unsigned char)at[i] < 0x20U) {
                    return false;
                }
            }
        }
    }
    return levels >= 2U;
}

/* Whether one topic can match both filters. */
static bool overlap(recon_span_t a, recon_span_t b)
{
    const char *p = (const char *)a.p;
    const char *q = (const char *)b.p;
    const char *const p_end = p + a.len;
    const char *const q_end = q + b.len;

    while (p <= p_end && q <= q_end) {
        const char *const x = p;
        const char *const y = q;
        const size_t xn = level(&p, p_end);
        const size_t yn = level(&q, q_end);

        if (x[0] == '#' || y[0] == '#') {
            return true;
        }
        if (x[0] != '+' && y[0] != '+' && (xn != yn || memcmp(x, y, xn) != 0)) {
            return false;
        }
    }
    /* One ended: the other goes on only with a '#', which matches no level too. */
    return (p > p_end && q > q_end) || (p <= p_end && *p == '#') || (q <= q_end && *q == '#');
}

/* What never goes into a store: its own messages, which would go round
 * without end, and what is worth nothing late (site-contract.md, 4.6). */
static bool never_stored(recon_span_t f)
{
    static const char *const topics[] = { "site/batch", "site/state", "+/register", "+/cfg/#", "+/health" };

    for (size_t i = 0; i < sizeof(topics) / sizeof(topics[0]); i++) {
        const recon_span_t t = { (const uint8_t *)topics[i], strlen(topics[i]) };

        if (overlap(f, t)) {
            return true;
        }
    }
    return false;
}

/* {"wait_ms": N}, with or without "live_ms": N. */
static bool waits_ok(recon_span_t v)
{
    static const char *const known[] = { "wait_ms", "live_ms" };
    recon_span_t n;
    uint64_t ms = 0;

    if (!only(v, known, 2) || !recon_cbor_get(v, "wait_ms", &n) || !recon_cbor_uint(n, &ms) || ms > WAIT_MAX_MS) {
        return false;
    }
    return !recon_cbor_get(v, "live_ms", &n) || (recon_cbor_uint(n, &ms) && ms <= WAIT_MAX_MS);
}

bool ref_site_readings_ok(const uint8_t *content, size_t len)
{
    static const char *const known[] = { "topics", "live_until" };
    const recon_span_t map = { content, len };
    recon_span_t filters[TOPICS_MAX];
    recon_span_t topics;
    recon_span_t at;
    recon_span_t v;
    uint64_t n = 0;
    uint64_t until = 0;

    if (is_empty(content, len)) {
        return true;
    }
    if (!only(map, known, 2) || !recon_cbor_get(map, "topics", &topics) || !recon_cbor_map(topics, &n, &at) ||
        n == 0U || n > TOPICS_MAX) {
        return false;
    }
    if (recon_cbor_get(map, "live_until", &v) && (!recon_cbor_uint(v, &until) || until > UNTIL_MAX)) {
        return false;
    }
    for (size_t i = 0; i < (size_t)n; i++) {
        if (!recon_cbor_bytes(at, RECON_CBOR_TSTR, &filters[i]) || !filter_ok(filters[i]) ||
            never_stored(filters[i])) {
            return false;
        }
        for (size_t k = 0; k < i; k++) {
            if (overlap(filters[i], filters[k])) {
                return false;   /* which wait would count? */
            }
        }
        if (!recon_cbor_next(&at) || !waits_ok(at)) {
            return false;
        }
        (void)recon_cbor_next(&at);
    }
    return true;
}

/* --- The files -------------------------------------------------------------------------- */

static bool path_of(const char *dir, const char *domain, char *path)
{
    const int n = snprintf(path, SMALL_PATH_MAX, "%s/%s.cbor", dir, domain);

    return n > 0 && (size_t)n < SMALL_PATH_MAX;
}

bool ref_site_dir_ok(const char *dir)
{
    char path[SMALL_PATH_MAX];

    return dir[0] != '\0' && path_of(dir, "readings", path);   /* the longer name */
}

ref_site_file_t ref_site_write(const char *dir, const char *domain, const uint8_t *content, size_t len)
{
    char path[SMALL_PATH_MAX];

    if (is_empty(content, len)) {
        return REF_SITE_KEPT;
    }
    if (!path_of(dir, domain, path)) {
        errno = ENAMETOOLONG;
        return REF_SITE_FAILED;
    }
    /* Readable by the site's other programs: who else may, the directory says. */
    return small_file_replace(path, (const char *)content, len, 0644U) ? REF_SITE_WRITTEN : REF_SITE_FAILED;
}
