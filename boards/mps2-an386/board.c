/*
 * The mps2-an386's UART0 and exit (board.h), and the C library's few
 * system calls. The address and registers are those of ARM's CMSDK UART,
 * as in AN386's documentation and QEMU's model.
 */
#include <errno.h>
#include <stdint.h>
#include <string.h>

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
#define UART_CTRL_RX_EN 2U
#define UART_STATE_TX_FULL 1U
#define UART_STATE_RX_FULL 2U

void board_init(void)
{
    UART0->bauddiv = 16U;
    UART0->ctrl = UART_CTRL_TX_EN | UART_CTRL_RX_EN;
}

int board_read(void)
{
    if ((UART0->state & UART_STATE_RX_FULL) == 0U) {
        return -1;
    }
    return (int)(UART0->data & 0xFFU);
}

void board_write(const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        while ((UART0->state & UART_STATE_TX_FULL) != 0U) {
        }
        UART0->data = (uint8_t)s[i];
    }
}

/* --- Restarts and the watchdog -------------------------------------------------------- */

/* CMSDK's APB watchdog, on the 25 MHz system clock. When its count ends it
 * raises the NMI, and starts again; at the next end it resets the board. */
typedef struct {
    volatile uint32_t load;
    // cppcheck-suppress unusedStructMember ; the register's place
    volatile uint32_t value;
    volatile uint32_t ctrl;
    volatile uint32_t intclr;
} cmsdk_watchdog_t;

#define WATCHDOG ((cmsdk_watchdog_t *)0x40008000UL)
#define WATCHDOG_LOCK (*(volatile uint32_t *)0x40008C00UL)
#define WATCHDOG_UNLOCK 0x1ACCE551UL
#define WATCHDOG_INT_AND_RESET 3U
#define CLOCK_KHZ 25000U

#define AIRCR (*(volatile uint32_t *)0xE000ED0CUL)
#define AIRCR_SYSRESETREQ 0x05FA0004UL

/* What a reset leaves (.noinit: the start-up doesn't clear it). check
 * tells it from what RAM holds when the power comes on. */
#define KEPT_RUNNING 0x52554e21UL
#define KEPT_ASKED 0x41534b21UL

static struct {
    volatile uint32_t state;
    volatile uint32_t starts;
    volatile uint32_t check;
} kept __attribute__((section(".noinit")));

static void keep(uint32_t state, uint32_t starts)
{
    kept.state = state;
    kept.starts = starts;
    kept.check = ~(state ^ starts);
}

board_start_t board_start_reason(uint32_t *starts)
{
    uint32_t state = kept.state;
    uint32_t n = kept.starts;
    board_start_t why = BOARD_POWER_ON;

    if (kept.check == ~(state ^ n) && (state == KEPT_RUNNING || state == KEPT_ASKED)) {
        why = state == KEPT_ASKED ? BOARD_RESTARTED : BOARD_WATCHDOG;
    } else {
        n = 0;
    }
    *starts = n + 1U;
    keep(KEPT_RUNNING, *starts);
    return why;
}

static _Noreturn void reset(void)
{
    __asm volatile("dsb");
    AIRCR = AIRCR_SYSRESETREQ;
    __asm volatile("dsb");
    for (;;) {
    }
}

_Noreturn void board_restart(void)
{
    __asm volatile("cpsid i");
    keep(KEPT_ASKED, kept.starts);
    reset();
}

void board_watchdog_start(uint32_t ms)
{
    WATCHDOG_LOCK = WATCHDOG_UNLOCK;
    WATCHDOG->load = ms * CLOCK_KHZ;
    WATCHDOG->ctrl = WATCHDOG_INT_AND_RESET;
    WATCHDOG_LOCK = 0;   /* a stray write can't stop it */
}

void board_watchdog_feed(void)
{
    WATCHDOG_LOCK = WATCHDOG_UNLOCK;
    WATCHDOG->intclr = 1;   /* counts from the load again */
    WATCHDOG_LOCK = 0;
}

/* The watchdog's count has ended: the reset now, rather than a count
 * later. If this fails too, that one comes. */
void NMI_Handler(void);
void NMI_Handler(void)
{
    board_write("board: watchdog\n", 16);
    reset();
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

/* A failed assert(): the C library would print it with fprintf(), which
 * has no file to write to here. Where it was, then a stop as abort()'s. */
_Noreturn void __assert_func(const char *file, int line, const char *func, const char *expr);
_Noreturn void __assert_func(const char *file, int line, const char *func, const char *expr)
{
    char digits[12];
    size_t n = sizeof(digits);
    unsigned int v = line > 0 ? (unsigned int)line : 0U;

    (void)func;
    do {
        digits[--n] = (char)('0' + v % 10U);
        v /= 10U;
    } while (v != 0U && n > 0U);
    board_write("board: assert ", 14);
    board_write(file, strlen(file));
    board_write(":", 1);
    board_write(&digits[n], sizeof(digits) - n);
    board_write(": ", 2);
    board_write(expr, strlen(expr));
    board_write("\n", 1);
    board_exit(98);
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
