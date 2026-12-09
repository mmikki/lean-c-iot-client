/*
 * The mps2-an386's UART0 and exit (board.h), and the C library's few
 * system calls. The address and registers are those of ARM's CMSDK UART,
 * as in AN386's documentation and QEMU's model.
 */
#include <errno.h>
#include <stdint.h>

#include "board.h"

typedef struct {
    volatile uint32_t data;
    volatile uint32_t state;
    volatile uint32_t ctrl;
    // cppcheck-suppress unusedStructMember ; the register's place
    volatile uint32_t intstatus;
    volatile uint32_t bauddiv;
} cmsdk_uart_t;

#define UART0 ((cmsdk_uart_t *)0x40004000UL)
#define UART_CTRL_TX_EN 1U
#define UART_STATE_TX_FULL 1U

void board_init(void)
{
    UART0->bauddiv = 16U;
    UART0->ctrl = UART_CTRL_TX_EN;
}

void board_write(const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        while ((UART0->state & UART_STATE_TX_FULL) != 0U) {
        }
        UART0->data = (uint8_t)s[i];
    }
}

/* ARM semihosting's SYS_EXIT_EXTENDED: the reason "application exit",
 * and the code QEMU exits with. */
_Noreturn void board_exit(int code)
{
    static volatile uint32_t block[2];

    block[0] = 0x20026U;   /* ADP_Stopped_ApplicationExit */
    block[1] = (uint32_t)code;
    __asm volatile("mov r0, #0x20\n"
                   "mov r1, %0\n"
                   "bkpt 0xab\n"
                   :
                   : "r"(block)
                   : "r0", "r1", "memory");
    for (;;) {
    }
}

/* No C heap: the client, Mbed TLS's pool and FreeRTOS's heap are all
 * static, so an allocation through malloc() is a mistake to find. */
void *_sbrk(int incr);
void *_sbrk(int incr)
{
    (void)incr;
    errno = ENOMEM;
    return (void *)-1;
}

void _exit(int code);
void _exit(int code)
{
    board_exit(code);
}

/* abort() and raise(): the C library's way to stop, as a fault. */
int _getpid(void);
int _getpid(void)
{
    return 1;
}

int _kill(int pid, int sig);
int _kill(int pid, int sig)
{
    (void)pid;
    (void)sig;
    board_write("board: abort\n", 13);
    board_exit(98);
}
