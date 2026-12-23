#include "running.h"

#include <stdint.h>
#include <stdio.h>

#include "bootutil/image.h"
#include "chip_flash.h"

/* The linker's (mps2-an386.ld): where this firmware starts, and the image's
 * header before that, if a boot loader started it. */
extern const uint8_t iotc_flash_base[];
extern const struct image_header iotc_image_header[];

char running_place(void)
{
    uintptr_t base = (uintptr_t)iotc_flash_base;

    return base >= CHIP_PLACE_B ? 'B' : base >= CHIP_PLACE_A ? 'A' : '-';
}

bool running_version(char out[RUNNING_VERSION_MAX + 1U])
{
    const struct image_header *h = iotc_image_header;

    out[0] = '\0';
    if (running_place() == '-' || h->ih_magic != IMAGE_MAGIC) {
        return false;
    }
    (void)snprintf(out, RUNNING_VERSION_MAX + 1U, "%u.%u.%u", (unsigned int)h->ih_ver.iv_major,
                   (unsigned int)h->ih_ver.iv_minor, (unsigned int)h->ih_ver.iv_revision);
    return true;
}
