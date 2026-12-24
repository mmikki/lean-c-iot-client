/*
 * The flash of a microcontroller, on QEMU's mps2-an386, which has none:
 * the 1 MB of the STM32C5A3, laid out for two versions of the firmware
 * (api-design.md, section 40). It is a file on the host, with the chip's
 * pages, rows and power cuts (flash_file.h), copied into the code memory,
 * where the firmware runs from it. TEST ONLY, except the layout.
 */
#ifndef CHIP_FLASH_H
#define CHIP_FLASH_H

#include <stdbool.h>
#include <stdint.h>

#include "iotc_flash.h"

#define CHIP_PAGE 8192U
#define CHIP_ROW 16U
#define CHIP_PAGES 128U
/* 0: the boot loader's, which the chip hides from the firmware (section 41):
 * its code, which nobody can write, a spare page, and the counter. */
#define CHIP_BOOT_SIZE 0xC000U
#define CHIP_COUNTER 0xE000U    /* a page: the lowest security counter that may start */
#define CHIP_PLACE_A 0x10000U
/* 0x60000: the store. Here it is a file of its own (flash_file.h). */
#define CHIP_PLACE_B 0xA0000U
#define CHIP_PLACE_SIZE 0x50000U

/* Open the host's file at path. The boot loader copies what it holds of the
 * places into the code memory. The firmware, which runs from there, leaves
 * that as it is, and what is before place A is hidden from it: it reads zeros
 * there and can't write, as on the chip. */
bool chip_flash_open(const char *path, uint32_t cut_at, bool boot_loader);
/* Worn out, for the tests: the row at this address can't be programmed, or
 * with CHIP_WORN_ALL nothing can be programmed or erased. */
#define CHIP_WORN_ALL 1U
void chip_flash_worn(uint32_t at);
/* Give the file back to the host. */
void chip_flash_close(void);

/* The whole chip: page 0 is at address 0. */
extern const iotc_flash_t chip_flash;

#endif /* CHIP_FLASH_H */
