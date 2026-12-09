/*
 * Provisioning areas: the firmware's settings, and the token's objects as
 * a factory leaves them (token/iotc_token.h). In QEMU, the test has QEMU
 * load them into the board's memory before the firmware starts
 * (api-design.md, section 17, decision 2; boards/mps2-an386/mps2-an386.ld);
 * tests/firmware/area.py writes them.
 *
 * An area is four bytes of magic, then items: a tag and a length, each
 * 16 bits little-endian, and the value. Tag 0 ends it. A tag may appear
 * more than once: area_next() walks them all.
 */
#ifndef IOTC_FW_AREA_H
#define IOTC_FW_AREA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AREA_SETTINGS_MAGIC "IOTS"
#define AREA_TOKEN_MAGIC "IOTK"

/* The settings' tags that every firmware reads. */
enum {
    AREA_SEED = 1,          /* TEST ONLY: test_entropy.c's seed, 32 bytes or more */
    AREA_FIRST_OWN = 16     /* a firmware's own tags start here */
};

typedef struct {
    const uint8_t *base;
    size_t size;
} area_t;

/* The board's, where QEMU loads them, AREA_BOARD_SIZE bytes each
 * (mps2-an386.ld). */
extern const uint8_t iotc_settings_area[], iotc_token_area[];
#define AREA_BOARD_SIZE (512U * 1024U)

/* Whether base, size bytes, holds an area with this magic. */
bool area_open(area_t *a, const uint8_t *base, size_t size, const char magic[4]);
/* The next item after *at (4 at first): true with its tag, value and
 * length, and *at moved past it; false at the end. */
bool area_next(const area_t *a, size_t *at, uint16_t *tag, const uint8_t **value, size_t *len);
/* The tag's value: true, with *value and *len, if the area has it. */
bool area_get(const area_t *a, uint16_t tag, const uint8_t **value, size_t *len);
/* A 32-bit little-endian value, or dflt. */
uint32_t area_u32(const area_t *a, uint16_t tag, uint32_t dflt);
/* A string, NUL-terminated into out: false if it is missing or doesn't
 * fit. */
bool area_str(const area_t *a, uint16_t tag, char *out, size_t size);

#endif /* IOTC_FW_AREA_H */
