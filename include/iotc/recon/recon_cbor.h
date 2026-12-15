/* Deterministic CBOR (RFC 8949, section 4.2.1), the subset the model
 * uses: integers, byte and text strings, arrays, maps, false, true and
 * null. The device checks content and messages, reads messages, and
 * writes its own; it never encodes a content. */
#ifndef RECON_CBOR_H
#define RECON_CBOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const uint8_t *p;
    size_t len;
} recon_span_t;

/* The checker: true if data is exactly one item of deterministic CBOR's
 * subset, nested at most RECON_MAX_DEPTH deep. */
bool recon_cbor_check(const uint8_t *data, size_t len);

/* Reading a checked item. A map's value by its text key, an unsigned
 * integer, a byte or text string's bytes, an array's count and first
 * item, a map's count of pairs and first key (its value is the item
 * after), and the item after one. Each is false if the item isn't so. */
bool recon_cbor_get(recon_span_t map, const char *key, recon_span_t *value);
bool recon_cbor_uint(recon_span_t item, uint64_t *out);
bool recon_cbor_bytes(recon_span_t item, int major, recon_span_t *out);
bool recon_cbor_array(recon_span_t item, uint64_t *count, recon_span_t *first);
bool recon_cbor_map(recon_span_t item, uint64_t *pairs, recon_span_t *first);
bool recon_cbor_next(recon_span_t *item);

#define RECON_CBOR_BSTR 2
#define RECON_CBOR_TSTR 3

/* Writing a message. With buf NULL it only counts. A writer that
 * overflowed has ok false. */
typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t len;
    bool ok;
} recon_writer_t;

void recon_w_init(recon_writer_t *w, uint8_t *buf, size_t cap);
void recon_w_head(recon_writer_t *w, int major, uint64_t n);
void recon_w_uint(recon_writer_t *w, uint64_t n);
void recon_w_bool(recon_writer_t *w, bool b);
void recon_w_bytes(recon_writer_t *w, int major, const uint8_t *p, size_t n);
void recon_w_text(recon_writer_t *w, const char *s);

#endif
