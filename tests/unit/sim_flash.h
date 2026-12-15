/*
 * A simulated flash, as the STM32C5's main flash behaves (api-design.md,
 * section 24.1): pages erased whole, 16 B rows programmed once each
 * between erases. It refuses what the chip can't do, and counts it, so a
 * test fails on a store that tries.
 *
 * Power can be cut at the Nth program or erase: before it, during it, or
 * after it. A program cut during leaves its rows as they were, written, or
 * unreadable, as their ECC would be on the chip; an erase cut during
 * leaves its page unreadable. An unreadable row reads as zeros, as the
 * board's driver gives it (iotc_flash.h), and can't be programmed until
 * its page is erased. From the cut on, the flash is off: every
 * operation fails until sim_flash_power_on(), the restart.
 */
#ifndef SIM_FLASH_H
#define SIM_FLASH_H

#include <stdbool.h>
#include <stdint.h>

#include "iotc_flash.h"

#define SIM_FLASH_PAGE 8192U
#define SIM_FLASH_ROW 16U
#define SIM_FLASH_PAGES 32U   /* 256 KB, the Nucleo store's (api-design.md, section 24.5) */
#define SIM_FLASH_ROWS (SIM_FLASH_PAGE / SIM_FLASH_ROW)

typedef enum {
    SIM_CUT_BEFORE,         /* the operation never starts */
    SIM_CUT_DURING_OLD,     /* a program: its rows as they were (still erased) */
    SIM_CUT_DURING_NEW,     /* a program: its rows written; an erase: the page erased */
    SIM_CUT_DURING_BAD,     /* its rows, or its page, unreadable */
    SIM_CUT_AFTER           /* done, then the power goes */
} sim_cut_t;

typedef struct {
    iotc_flash_t flash;
    uint8_t data[SIM_FLASH_PAGES][SIM_FLASH_PAGE];
    bool programmed[SIM_FLASH_PAGES][SIM_FLASH_ROWS];
    bool unreadable[SIM_FLASH_PAGES][SIM_FLASH_ROWS];
    bool off;
    long ops;               /* programs and erases since power on */
    long cut_at;            /* the operation to cut at, from 1; 0: none */
    sim_cut_t cut;
    long misuse;            /* operations the chip would refuse */
    long programs, erases;  /* in all */
} sim_flash_t;

/* A new flash, erased. */
void sim_flash_init(sim_flash_t *f);

/* The restart: power on, the next cut cleared. */
void sim_flash_power_on(sim_flash_t *f);

#endif /* SIM_FLASH_H */
