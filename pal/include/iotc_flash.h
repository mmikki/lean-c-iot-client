/*
 * A flash for the PAL's store (api-design.md, section 24): pages that are
 * erased whole, and rows programmed once each between erases, as the
 * STM32C5's main flash has them (8 KB pages, 16 B rows with ECC). A board
 * gives one; the store (iotc_store_lfs.h) puts LittleFS on it.
 *
 * Each function returns 0, or a LittleFS error: LFS_ERR_IO for a flash
 * that failed. A row that can't be read, such as one whose program a
 * power loss cut (its ECC fails), reads as zeros, not as an error:
 * LittleFS's checksums then refuse it, and it falls back to what was
 * there before. An error would fail its mount (api-design.md, section
 * 24.5).
 */
#ifndef IOTC_FLASH_H
#define IOTC_FLASH_H

#include <stdint.h>

typedef struct iotc_flash {
    uint32_t page_size;     /* the erase unit, in bytes */
    uint32_t pages;
    uint32_t row_size;      /* the program unit: a program is whole rows, each once per erase */
    /* Read len bytes at off in page, both multiples of row_size. */
    int (*read)(const struct iotc_flash *f, uint32_t page, uint32_t off, void *buf, uint32_t len);
    /* Program whole, erased rows. */
    int (*prog)(const struct iotc_flash *f, uint32_t page, uint32_t off, const void *buf, uint32_t len);
    /* Erase a page. */
    int (*erase)(const struct iotc_flash *f, uint32_t page);
    void *ctx;              /* the board's */
} iotc_flash_t;

#endif /* IOTC_FLASH_H */
