/*
 * Spike on FreeRTOS: what the firmware's platform file (fw_platform.c) and
 * socket layer (sockets.c) give fw_main.c.
 */
#ifndef SPIKE_FW_H
#define SPIKE_FW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* TEST ONLY: seed the stand-in for the board's TRNG. */
void fw_seed_test_entropy(const uint8_t *seed, size_t len);

/* Stop QEMU with this exit code (semihosting). */
void fw_exit(int code) __attribute__((noreturn));

/* Whether a closed socket is still sending what was left (sockets.c). */
bool sockets_closing(void);

#endif /* SPIKE_FW_H */
