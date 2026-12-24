/*
 * The mps2-an386's memory, as QEMU models it: 4 MiB of code memory at 0
 * (FLASH here) and 4 MiB of RAM at 0x20000000. No C heap (board.c): the
 * stack below is main()'s, before FreeRTOS starts; then each task has its
 * own.
 *
 * The RAM's last MiB holds the areas a test has QEMU load before the
 * firmware starts (board.h): the start-up neither loads nor clears them.
 *
 * A firmware that a boot loader starts is linked for its place in the code
 * memory, by iotc_flash_origin and iotc_flash_length (firmware/CMakeLists.txt).
 * KEPT has one address in every version and in the boot loader, as what one
 * leaves there before a reset is read by another after it.
 */
MEMORY
{
    FLASH (rx)  : ORIGIN = DEFINED(iotc_flash_origin) ? iotc_flash_origin : 0,
                  LENGTH = DEFINED(iotc_flash_length) ? iotc_flash_length : 4M
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 3M - 256
    KEPT  (rw)  : ORIGIN = 0x202FFF00, LENGTH = 256
    AREAS (r)   : ORIGIN = 0x20300000, LENGTH = 1M
}
ENTRY(Reset_Handler)

iotc_settings_area = ORIGIN(AREAS);              /* the firmware's settings */
iotc_token_area = ORIGIN(AREAS) + 512K;          /* the token's objects */

iotc_flash_base = ORIGIN(FLASH);                 /* 0: no boot loader */
iotc_image_header = DEFINED(iotc_flash_origin) ? iotc_flash_origin - 0x400 : 0;   /* MCUboot's */

_Main_Stack_Size = 0x2000;
_estack = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
    .isr_vector :
    {
        KEEP(*(.isr_vector))
        . = ALIGN(4);
    } > FLASH

    .text :
    {
        *(.text*)
        KEEP(*(.init))
        KEEP(*(.fini))
        *(.rodata*)
        . = ALIGN(4);
    } > FLASH

    .ARM.exidx :
    {
        __exidx_start = .;
        *(.ARM.exidx* .gnu.linkonce.armexidx.*)
        __exidx_end = .;
    } > FLASH

    _sidata = LOADADDR(.data);
    .data :
    {
        . = ALIGN(4);
        _sdata = .;
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > FLASH

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _sbss = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM

    _end = .;
    end = .;
    ASSERT(_end + _Main_Stack_Size <= _estack, "RAM overflowed into main()'s stack")

    /* Neither loaded nor cleared: what outlives a reset (board.c). */
    .noinit (NOLOAD) :
    {
        . = ALIGN(4);
        *(.noinit*)
        ASSERT(. <= 128, "the boot loader's word to the firmware has the second half");
        . = 128;
        *(.handover)
        . = ALIGN(4);
    } > KEPT
}
