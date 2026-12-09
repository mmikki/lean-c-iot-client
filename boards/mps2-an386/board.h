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

/* UART0 on, for board_write(). The start-up calls it before main(). */
void board_init(void);

/* Bytes to UART0, which QEMU gives its standard output. */
void board_write(const char *s, size_t len);

/* A byte from UART0, which QEMU gives its standard input, or -1 if none
 * has come. */
int board_read(void);

/* End the run: QEMU exits with code. */
_Noreturn void board_exit(int code);

#endif /* BOARD_H */
