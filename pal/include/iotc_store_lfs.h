/*
 * The PAL's store on a flash, through LittleFS (api-design.md, section 24):
 * what pal_store_read(), pal_store_read_at(), pal_store_write() and
 * pal_store_erase() need, for a PAL to call. Portable: the FreeRTOS PAL
 * uses it, and the unit tests run it on a simulated flash.
 *
 * Each record is a file, named as the record. A write is whole or not at
 * all: the parts go to a file of its own, which then replaces the
 * record's in one step, as LittleFS renames atomically. What a power loss
 * leaves of a write is removed at the next mount.
 *
 * One task at a time: the client's loop.
 */
#ifndef IOTC_STORE_LFS_H
#define IOTC_STORE_LFS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "iotc_flash.h"
#include "iotc_pal.h"
#include "lfs.h"

/* LittleFS's caches, three of them. A record keeps to its directory, not
 * a page of its own, only as long as it fits one: with 8 KB pages, every
 * larger record would take 8 KB. 1 KB holds a reconciliation domain at its
 * default largest, 512 B, with its header, and a registration domain. */
#ifndef IOTC_STORE_CACHE
#define IOTC_STORE_CACHE 1024U
#endif
#define IOTC_STORE_LOOKAHEAD 16U   /* bits for 128 pages */
#define IOTC_STORE_NAME_MAX 32U    /* a record's name; the store adds ".t" */

typedef struct {
    const iotc_flash_t *flash;
    bool mounted;
    int error;              /* LittleFS's, from a mount that failed */
    lfs_t lfs;
    struct lfs_config cfg;
    lfs_file_t file;
    struct lfs_file_config file_cfg;   /* LittleFS keeps a pointer to it while the file is open */
    uint8_t read_buf[IOTC_STORE_CACHE];
    uint8_t prog_buf[IOTC_STORE_CACHE];
    uint8_t file_buf[IOTC_STORE_CACHE];
    uint32_t lookahead[IOTC_STORE_LOOKAHEAD / 4U];
} iotc_store_lfs_t;

/* Mount the flash's file system: finish what a power loss left half done
 * in LittleFS, then remove what it left of a write. A flash without one,
 * such as a new device's, is formatted first, and *formatted says so.
 * IOTC_E_INTERNAL if it can't be mounted even then, or if the flash
 * fails: that flash is left as it is, not formatted, and s->error has
 * LittleFS's error. */
iotc_status_t iotc_store_lfs_mount(iotc_store_lfs_t *s, const iotc_flash_t *flash, bool *formatted);
void iotc_store_lfs_unmount(iotc_store_lfs_t *s);

/* As pal_store_read(), pal_store_read_at(), pal_store_write() and
 * pal_store_erase() (iotc_pal.h). A store that isn't mounted has no
 * records: IOTC_E_NOT_FOUND. A write that doesn't fit is IOTC_E_FULL, and
 * the record is as it was. */
iotc_status_t iotc_store_lfs_read(iotc_store_lfs_t *s, const char *name, uint8_t *buf, size_t cap, size_t *len);
iotc_status_t iotc_store_lfs_read_at(iotc_store_lfs_t *s, const char *name, size_t offset, uint8_t *buf,
                                     size_t len, size_t *got);
iotc_status_t iotc_store_lfs_write(iotc_store_lfs_t *s, const char *name, const iotc_blob_t *parts, size_t n);
void iotc_store_lfs_erase(iotc_store_lfs_t *s, const char *name);

/* The pages in use, for the measurements. */
long iotc_store_lfs_used(iotc_store_lfs_t *s);

#endif /* IOTC_STORE_LFS_H */
