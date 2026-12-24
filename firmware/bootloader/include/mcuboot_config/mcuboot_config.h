/*
 * MCUboot's settings (docs/api-design.md, section 40). As little as
 * possible: the boot loader can't be updated in the field, so what isn't in
 * it can't be at fault. No swapping of images, no recovery over a serial
 * port, no encryption.
 */
#ifndef MCUBOOT_CONFIG_H
#define MCUBOOT_CONFIG_H

/* ECDSA with P-256 and SHA-256, through PSA. */
#define MCUBOOT_SIGN_EC256
#define MCUBOOT_USE_PSA_CRYPTO

/* Start an image where it lies, and go back if it isn't confirmed (40.3). */
#define MCUBOOT_DIRECT_XIP
#define MCUBOOT_DIRECT_XIP_REVERT
#define MCUBOOT_BOOTUTIL_LIB_FOR_REVERT

/* The signature at every start, not only the first. */
#define MCUBOOT_VALIDATE_PRIMARY_SLOT
/* Nothing below the counter of the last confirmed image (40.7). */
#define MCUBOOT_HW_ROLLBACK_PROT
#ifndef IOTC_BOOTLOADER
/* The firmware refuses an update that needs a raise which has no room left. The
 * boot loader starts one that was confirmed all the same (counter.c). */
#define MCUBOOT_HW_ROLLBACK_PROT_COUNTER_LIMITED
#endif
/* Only for this model. */
#define MCUBOOT_UUID_CID
/* Checks doubled, against faults forced from outside. */
#define MCUBOOT_FIH_PROFILE_MEDIUM

#define MCUBOOT_IMAGE_NUMBER 1
#define MCUBOOT_USE_FLASH_AREA_GET_SECTORS
#define MCUBOOT_MAX_IMG_SECTORS 40   /* CHIP_PLACE_SIZE / CHIP_PAGE */
#define MCUBOOT_BOOT_MAX_ALIGN 16    /* CHIP_ROW */

/* Its own checks stop the start in every build, also with NDEBUG. */
#define MCUBOOT_HAVE_ASSERT_H

#ifdef IOTC_BOOTLOADER
#include "board.h"
#define MCUBOOT_WATCHDOG_FEED() board_watchdog_feed()
#else
#define MCUBOOT_WATCHDOG_FEED() do { } while (0)   /* the firmware's client's loop feeds it */
#endif

#endif /* MCUBOOT_CONFIG_H */
