/*
 * The store's flash on QEMU's mps2-an386, which has none to keep: a file
 * on the host, through semihosting, so what the firmware stores outlives
 * QEMU (api-design.md, section 24). It has the STM32C5's pages of 8 KB
 * and rows of 16 B, as many pages as it is opened with, and the
 * chip's rules: a page is erased whole, to 0xff; a row is programmed once
 * between erases. TEST ONLY.
 *
 * A power cut, for the tests: at the cut_at-th program or erase since the
 * start, the firmware stops with FLASH_FILE_CUT_EXIT. A program cut leaves
 * its rows as zeros, as the board's driver reads a row whose ECC fails
 * (iotc_flash.h); an erase cut leaves its page as it was.
 *
 * A flash worn out, for the tests: with failing, every program and erase
 * is refused and changes nothing, while reads go on.
 */
#ifndef FLASH_FILE_H
#define FLASH_FILE_H

#include <stdbool.h>
#include <stdint.h>

#include "iotc_flash.h"

#define FLASH_FILE_PAGE 8192U
#define FLASH_FILE_PAGES 32U   /* the store's, as the Nucleo's will have */
#define FLASH_FILE_ROW 16U
#define FLASH_FILE_CUT_EXIT 75   /* the exit code of a cut */

typedef struct {
    iotc_flash_t flash;
    int handle;         /* semihosting's */
    uint32_t ops;       /* programs and erases since the start */
    uint32_t cut_at;    /* from 1; 0: none */
    bool failing;
    uint32_t refused;   /* programs the chip would refuse: a row not erased */
} flash_file_t;

/* Open the file at path, the host's, as f's flash of so many pages: a new
 * one is made, erased. false if the host refuses it. */
bool flash_file_open(flash_file_t *f, const char *path, uint32_t pages, uint32_t cut_at, bool failing);
/* Give it back to the host. */
void flash_file_close(const flash_file_t *f);

#endif /* FLASH_FILE_H */
