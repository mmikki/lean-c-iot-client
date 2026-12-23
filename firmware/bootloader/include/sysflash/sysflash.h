/* The names of the flash's areas for MCUboot (flash_map.c). */
#ifndef SYSFLASH_H
#define SYSFLASH_H

#define FLASH_AREA_BOOTLOADER 0
#define FLASH_AREA_IMAGE_PRIMARY(image) ((void)(image), 1)     /* place A */
#define FLASH_AREA_IMAGE_SECONDARY(image) ((void)(image), 2)   /* place B */

#endif /* SYSFLASH_H */
