/* Deterministic CBOR: the checker, a reader and a writer. */
#include "recon_cbor.h"

#include <string.h>

#include "recon_config.h"

/* An item's head: its major type and argument, and where what follows it
 * starts. Shortest form only, no indefinite lengths. 0 if not so. */
static size_t head(const uint8_t *d, size_t len, size_t pos, int *major, uint64_t *arg)
{
    if (pos >= len) {
        return 0;
    }
    unsigned ai = d[pos] & 31u;
    *major = d[pos] >> 5;
    pos++;
    if (ai < 24) {
        *arg = ai;
        return pos;
    }
    if (ai > 27) {
        return 0;
    }
    size_t size = (size_t)1 << (ai - 24);
    if (size > len - pos) {
        return 0;
    }
    uint64_t n = 0;
    for (size_t i = 0; i < size; i++) {
        n = n << 8 | d[pos + i];
    }
    uint64_t least = size == 1 ? 24 : (uint64_t)1 << (4 * size);
    if (n < least) {
        return 0;   /* not in its shortest form */
    }
    *arg = n;
    return pos + size;
}

/* Strict UTF-8: no overlong forms, no surrogates, nothing past U+10FFFF. */
static bool utf8(const uint8_t *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        size_t more;
        uint32_t cp, min;
        if (c < 0x80) {
            i++;
            continue;
        } else if ((c & 0xE0) == 0xC0) {
            more = 1, cp = (uint32_t)c & 0x1Fu, min = 0x80;
        } else if ((c & 0xF0) == 0xE0) {
            more = 2, cp = (uint32_t)c & 0x0Fu, min = 0x800;
        } else if ((c & 0xF8) == 0xF0) {
            more = 3, cp = (uint32_t)c & 0x07u, min = 0x10000;
        } else {
            return false;
        }
        if (more > n - i - 1) {
            return false;
        }
        for (size_t k = 1; k <= more; k++) {
            if ((s[i + k] & 0xC0) != 0x80) {
                return false;
            }
            cp = cp << 6 | (s[i + k] & 0x3Fu);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            return false;
        }
        i += more + 1;
    }
    return true;
}

/* A container being checked: its items still to come (a map's keys and
 * values each count), and for a map whether a key comes next and where the
 * last key was. */
typedef struct {
    size_t left;
    size_t last, last_len;
    bool map, key_next;
} open_t;

/* One scalar, or a container's head, from pos; where it ends, 0 if it
 * isn't deterministic CBOR of the subset. A container's head gives its
 * count in n. */
static size_t one(const uint8_t *d, size_t len, size_t pos, int *major, uint64_t *n)
{
    size_t start = pos;
    pos = head(d, len, pos, major, n);
    if (pos == 0) {
        return 0;
    }
    switch (*major) {
    case 0:
    case 1:
        return pos;
    case 2:
    case 3:
        if (*n > len - pos || (*major == 3 && !utf8(d + pos, (size_t)*n))) {
            return 0;
        }
        return pos + (size_t)*n;
    case 4:
    case 5:
        /* Each item takes a byte at least: a count beyond what's left can't be. */
        return *n <= (len - pos) / (*major == 5 ? 2U : 1U) ? pos : 0;
    case 7:
        return d[start] == 0xF4 || d[start] == 0xF5 || d[start] == 0xF6 ? pos : 0;   /* not a float */
    default:
        return 0;   /* a tag */
    }
}

/* Checks one item from pos, and gives where it ends; 0 if it isn't
 * deterministic CBOR of the subset nested at most RECON_MAX_DEPTH deep.
 * A loop over the open containers, not a recursion: the stack has a bound
 * (EVT-9). */
static size_t item(const uint8_t *d, size_t len, size_t pos)
{
    open_t open[RECON_MAX_DEPTH];
    int top = -1;   /* the innermost open container */
    for (;;) {
        size_t start = pos;
        int major;
        uint64_t n;
        bool key = top >= 0 && open[top].map && open[top].key_next;
        pos = one(d, len, pos, &major, &n);
        if (pos == 0 || (key && (major == 4 || major == 5))) {
            return 0;   /* not CBOR of the subset, or a key that isn't a scalar */
        }
        if ((major == 4 || major == 5) && n > 0) {
            if (top + 1 >= RECON_MAX_DEPTH) {
                return 0;   /* nested too deep */
            }
            top++;
            open[top].left = (size_t)n * (major == 5 ? 2U : 1U);
            open[top].last = 0;
            open[top].last_len = 0;
            open[top].map = major == 5;
            open[top].key_next = true;
            continue;
        }
        /* An item done, from start to pos: it counts in the containers
         * around it, and closes those it was the last of. */
        while (top >= 0) {
            open_t *o = &open[top];
            if (o->map && o->key_next) {
                /* Keys in the bytewise order of their encodings, none repeated. */
                size_t klen = pos - start;
                size_t common = klen < o->last_len ? klen : o->last_len;
                int c = memcmp(d + start, d + o->last, common);
                if (o->last_len != 0 && (c < 0 || (c == 0 && klen <= o->last_len))) {
                    return 0;
                }
                o->last = start;
                o->last_len = klen;
            }
            o->key_next = !o->key_next;
            if (--o->left > 0) {
                break;
            }
            top--;   /* closed; a container is never a key, so start isn't needed */
        }
        if (top < 0) {
            return pos;
        }
    }
}

bool recon_cbor_check(const uint8_t *data, size_t len)
{
    return len > 0 && item(data, len, 0) == len;
}

/* --- Reading a checked item --------------------------------------------------- */

bool recon_cbor_next(recon_span_t *it)
{
    size_t end = item(it->p, it->len, 0);
    if (end == 0) {
        return false;
    }
    it->p += end;
    it->len -= end;
    return true;
}

bool recon_cbor_get(recon_span_t map, const char *key, recon_span_t *value)
{
    int major;
    uint64_t n;
    size_t pos = head(map.p, map.len, 0, &major, &n);
    if (pos == 0 || major != 5) {
        return false;
    }
    recon_span_t it = {map.p + pos, map.len - pos};
    size_t klen = strlen(key);
    for (uint64_t i = 0; i < n; i++) {
        recon_span_t k;
        bool match = recon_cbor_bytes(it, RECON_CBOR_TSTR, &k) && k.len == klen && memcmp(k.p, key, klen) == 0;
        if (!recon_cbor_next(&it)) {
            return false;
        }
        if (match) {
            *value = it;
            return true;
        }
        if (!recon_cbor_next(&it)) {
            return false;
        }
    }
    return false;
}

bool recon_cbor_uint(recon_span_t it, uint64_t *out)
{
    int major;
    return head(it.p, it.len, 0, &major, out) != 0 && major == 0;
}

bool recon_cbor_bytes(recon_span_t it, int want, recon_span_t *out)
{
    int major;
    uint64_t n;
    size_t pos = head(it.p, it.len, 0, &major, &n);
    if (pos == 0 || major != want || n > it.len - pos) {
        return false;
    }
    out->p = it.p + pos;
    out->len = (size_t)n;
    return true;
}

bool recon_cbor_array(recon_span_t it, uint64_t *count, recon_span_t *first)
{
    int major;
    size_t pos = head(it.p, it.len, 0, &major, count);
    if (pos == 0 || major != 4) {
        return false;
    }
    first->p = it.p + pos;
    first->len = it.len - pos;
    return true;
}

bool recon_cbor_map(recon_span_t it, uint64_t *pairs, recon_span_t *first)
{
    int major;
    size_t pos = head(it.p, it.len, 0, &major, pairs);
    if (pos == 0 || major != 5) {
        return false;
    }
    first->p = it.p + pos;
    first->len = it.len - pos;
    return true;
}

/* --- Writing ---------------------------------------------------------------------- */

void recon_w_init(recon_writer_t *w, uint8_t *buf, size_t cap)
{
    w->buf = buf;
    w->cap = cap;
    w->len = 0;
    w->ok = true;
}

static void put(recon_writer_t *w, const uint8_t *p, size_t n)
{
    if (w->buf != NULL) {
        if (n > w->cap - w->len) {
            w->ok = false;
            return;
        }
        memcpy(w->buf + w->len, p, n);
    }
    w->len += n;
}

void recon_w_head(recon_writer_t *w, int major, uint64_t n)
{
    uint8_t h[9];
    size_t size;
    unsigned ai;
    if (n < 24) {
        size = 0, ai = (unsigned)n;
    } else if (n <= 0xFF) {
        size = 1, ai = 24;
    } else if (n <= 0xFFFF) {
        size = 2, ai = 25;
    } else if (n <= 0xFFFFFFFFu) {
        size = 4, ai = 26;
    } else {
        size = 8, ai = 27;
    }
    h[0] = (uint8_t)((unsigned)major << 5 | ai);
    for (size_t i = 0; i < size; i++) {
        h[1 + i] = (uint8_t)(n >> (8 * (size - 1 - i)));
    }
    put(w, h, 1 + size);
}

void recon_w_uint(recon_writer_t *w, uint64_t n)
{
    recon_w_head(w, 0, n);
}

void recon_w_bool(recon_writer_t *w, bool b)
{
    uint8_t v = (uint8_t)(b ? 0xF5U : 0xF4U);
    put(w, &v, 1);
}

void recon_w_bytes(recon_writer_t *w, int major, const uint8_t *p, size_t n)
{
    recon_w_head(w, major, n);
    put(w, p, n);
}

void recon_w_text(recon_writer_t *w, const char *s)
{
    recon_w_bytes(w, RECON_CBOR_TSTR, (const uint8_t *)s, strlen(s));
}
