/*
 * The boot loader (docs/api-design.md, section 40): MCUboot decides which of
 * the two places starts, and this starts it. It never changes in the
 * field, so there is as little of it as possible.
 *
 * It never waits for anyone. If nothing may start, the watchdog resets the
 * board, and it tries again. The same watchdog runs on into the firmware,
 * so one that hangs before it starts its own is reset too.
 */
#include <stdint.h>
#include <string.h>

#include <psa/crypto.h>

#include "area.h"
#include "board.h"
#include "bootutil/bootutil.h"
#include "bootutil/bootutil_public.h"
#include "chip_flash.h"
#include "counter.h"
#include "flash_map_backend/flash_map_backend.h"
#include "handover.h"
#include "mbedtls/memory_buffer_alloc.h"
#include "mcuboot_config/mcuboot_assert.h"

#define WATCHDOG_MS 30000U
#define RETRY_MS 5000U
#define HEAP 1024U   /* the crypto's working memory: 256 bytes used, measured with IOTC_BOOT_MEASURE */

/* TEST ONLY: where QEMU's flash is (tests/firmware/conftest.py). */
#define TAG_CHIP_FILE 15U
#define TAG_BOOT_CUT 14U
#define TAG_BOOT_WORN 13U   /* chip_flash_worn() */

static void say(const char *s)
{
    board_write(s, strlen(s));
}

static void say_u32(uint32_t v)
{
    char digits[10];
    size_t n = sizeof(digits);

    do {
        digits[--n] = (char)('0' + (char)(v % 10U));
        v /= 10U;
    } while (v != 0U);
    board_write(&digits[n], sizeof(digits) - n);
}

_Noreturn void iotc_boot_stop(const char *why)
{
    say("boot: ");
    say(why);
    say("\n");
    board_watchdog_start(RETRY_MS);
    for (;;) {
    }
}

/* PSA wants a source of random numbers. Checking a signature needs none, so
 * there is none, and it says so. */
psa_status_t mbedtls_psa_external_get_random(mbedtls_psa_external_random_context_t *context, uint8_t *output,
                                             size_t output_size, size_t *output_length)
{
    (void)context;
    (void)output;
    (void)output_size;
    *output_length = 0;
    return PSA_ERROR_INSUFFICIENT_ENTROPY;
}

/* Hand over to the firmware whose vector table is at `at`. */
static _Noreturn void start(uint32_t at, uint32_t stack, uint32_t reset)
{
    *(volatile uint32_t *)0xE000ED08UL = at;   /* VTOR */
    __asm volatile("dsb\n"
                   "isb\n"
                   "msr msp, %0\n"
                   "bx %1\n"
                   :
                   : "r"(stack), "r"(reset));
    __builtin_unreachable();
}

/* MCUboot notes a trial's first start in one row before it makes it, and goes
 * back at the next start. If the power was cut in that write, or the row
 * is worn out, the note can't be written any more. MCUboot (2.5.2, its issue
 * 3066) then starts the image all the same, every time, and never goes
 * back. So such a trial is over here: without its last page MCUboot erases
 * the image at the next start. The cloud can order it again.
 *
 * If the flash refuses even that, the image starts: a device that may work is
 * better than one that never does. Its signature was checked as always. */
static void end_trial_without_note(uint32_t place)
{
    const struct flash_area *fa;
    struct boot_swap_state s;

    if (flash_area_open(place == CHIP_PLACE_A ? 1 : 2, &fa) != 0 || boot_read_swap_state(fa, &s) != 0 ||
        s.image_ok == BOOT_FLAG_SET || s.copy_done == BOOT_FLAG_SET) {
        return;
    }
    say("boot: a trial without its note is over\n");
    if (flash_area_erase(fa, CHIP_PLACE_SIZE - CHIP_PAGE, CHIP_PAGE) == 0 && boot_read_swap_state(fa, &s) == 0 &&
        s.magic != BOOT_MAGIC_GOOD) {
        board_restart();
    }
    say("boot: the flash refuses, so it starts\n");
}

int main(void)
{
    static unsigned char heap[HEAP];
    static char path[256];
    struct boot_rsp rsp;
    uint32_t vectors[CHIP_ROW / sizeof(uint32_t)];   /* first the stack, then the reset handler */
    uint32_t at;
    const struct image_version *v;
    handover_t word;
    area_t settings;
    fih_ret rc;

    board_watchdog_start(WATCHDOG_MS);
    if (!area_open(&settings, iotc_settings_area, AREA_BOARD_SIZE, AREA_SETTINGS_MAGIC) ||
        !area_str(&settings, TAG_CHIP_FILE, path, sizeof(path)) ||
        !chip_flash_open(path, area_u32(&settings, TAG_BOOT_CUT, 0), true)) {
        iotc_boot_stop("no flash");
    }
    chip_flash_worn(area_u32(&settings, TAG_BOOT_WORN, 0));
    mbedtls_memory_buffer_alloc_init(heap, sizeof(heap));
    if (psa_crypto_init() != PSA_SUCCESS) {
        iotc_boot_stop("no crypto");
    }
    memset(&rsp, 0, sizeof(rsp));
    FIH_CALL(boot_go, rc, &rsp);
    if (FIH_NOT_EQ(rc, FIH_SUCCESS)) {
        iotc_boot_stop("nothing to start");
    }
    end_trial_without_note(rsp.br_image_off);
#ifdef IOTC_BOOT_MEASURE
    {
        size_t peak, blocks;

        mbedtls_memory_buffer_alloc_max_get(&peak, &blocks);
        say("boot: heap ");
        say_u32((uint32_t)peak);
        say("\n");
    }
#endif
    at = rsp.br_image_off + rsp.br_hdr->ih_hdr_size;
    if (chip_flash.read(&chip_flash, at / CHIP_PAGE, at % CHIP_PAGE, vectors, sizeof(vectors)) != 0) {
        iotc_boot_stop("no flash");
    }
    v = &rsp.br_hdr->ih_ver;
    say(rsp.br_image_off == CHIP_PLACE_A ? "boot: A " : "boot: B ");
    say_u32(v->iv_major);
    say(".");
    say_u32(v->iv_minor);
    say(".");
    say_u32(v->iv_revision);
    say("\n");
    /* After boot_go(), which may have raised it. */
    if (!counter_get(&word.counter, &word.room)) {
        iotc_boot_stop("no flash");
    }
    handover_leave(&word);
    chip_flash_close();
    board_watchdog_feed();
    start(at, vectors[0], vectors[1]);
}
