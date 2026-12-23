/*
 * QEMU's mps2-an386 (ARM's AN386, a Cortex-M4 on the MPS2 board): what the
 * firmware needs from the board. Run as
 *
 *   qemu-system-arm -machine mps2-an386 -cpu cortex-m4 -kernel FW.axf \
 *       -display none -monitor none -serial stdio \
 *       -semihosting-config enable=on,target=native
 *
 * UART0 is the console, both ways: QEMU's standard output and input. QEMU
 * exits with the firmware's exit code, through semihosting.
 */
#ifndef BOARD_H
#define BOARD_H

#include <stddef.h>
#include <stdint.h>

/* UART0 on, for board_write(). The start-up calls it before main(). */
void board_init(void);

/* Bytes to UART0, which QEMU gives its standard output. */
void board_write(const char *s, size_t len);

/* A byte from UART0, which QEMU gives its standard input, or -1 if none
 * has come. */
int board_read(void);

/* Why the firmware started. QEMU's board has no register that says it, so
 * it is a word kept in RAM, which outlives a reset but not a new QEMU. A
 * board with such a register reads that instead. */
typedef enum {
    BOARD_POWER_ON,         /* RAM held nothing */
    BOARD_RESTARTED,        /* board_restart() */
    BOARD_WATCHDOG          /* nobody asked: only the watchdog resets this board so */
} board_start_t;

/* Once, first in main(): why, and in *starts how many since the power came
 * on, from 1. */
board_start_t board_start_reason(uint32_t *starts);

/* Reset the board, asked for: the next board_start_reason() says so. */
_Noreturn void board_restart(void);

/* The hardware watchdog, 1 to 170000 ms: from the call on, it resets the board
 * that long after it was last fed. It can't be stopped. */
void board_watchdog_start(uint32_t ms);
void board_watchdog_feed(void);

/* End the run: QEMU exits with code. */
_Noreturn void board_exit(int code);

#endif /* BOARD_H */
