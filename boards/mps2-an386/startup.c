/*
 * Start-up for the mps2-an386: the vector table, the reset handler, and
 * faults that say so on UART0 and end the run, so that a test fails at once
 * rather than waiting for its time limit.
 */
#include <stddef.h>
#include <stdint.h>

#include "board.h"

/* The linker's (mps2-an386.ld): each bounds a region. */
extern uint32_t _estack[], _sidata[], _sdata[], _edata[], _sbss[], _ebss[];
extern int main(void);

void Reset_Handler(void);
/* FreeRTOS's, when it is linked: the boot loader has none. */
void vPortSVCHandler(void) __attribute__((weak, alias("Unexpected_Handler")));
void xPortPendSVHandler(void) __attribute__((weak, alias("Unexpected_Handler")));
void xPortSysTickHandler(void) __attribute__((weak, alias("Unexpected_Handler")));
/* The Ethernet controller's interrupt: the network driver's, when it is
 * linked; otherwise an unexpected interrupt. */
void EthernetISR(void) __attribute__((weak, alias("Unexpected_Handler")));

static void fault(const char *what, int code)
{
    static const char prefix[] = "board: ";
    size_t len = 0;

    while (what[len] != '\0') {
        len++;
    }
    board_write(prefix, sizeof(prefix) - 1U);
    board_write(what, len);
    board_write("\n", 1);
    board_exit(code);
}

void HardFault_Handler(void);
void HardFault_Handler(void)
{
    fault("hard fault", 90);
}

void MemManage_Handler(void);
void MemManage_Handler(void)
{
    fault("memory management fault", 91);
}

void BusFault_Handler(void);
void BusFault_Handler(void)
{
    fault("bus fault", 92);
}

void UsageFault_Handler(void);
void UsageFault_Handler(void)
{
    fault("usage fault", 93);
}

void NMI_Handler(void);
void Unexpected_Handler(void);
void Unexpected_Handler(void)
{
    fault("unexpected interrupt", 94);
}

__attribute__((section(".isr_vector"), used)) static void (*const vectors[])(void) = {
    (void (*)(void))_estack,
    Reset_Handler,
    NMI_Handler,          /* the watchdog's (board.c) */
    HardFault_Handler,
    MemManage_Handler,
    BusFault_Handler,
    UsageFault_Handler,
    0, 0, 0, 0,
    vPortSVCHandler,
    Unexpected_Handler,   /* DebugMon */
    0,
    xPortPendSVHandler,
    xPortSysTickHandler,
    /* External interrupts 0 to 12: UARTs, GPIO, timers, SPI. */
    Unexpected_Handler, Unexpected_Handler, Unexpected_Handler, Unexpected_Handler, Unexpected_Handler,
    Unexpected_Handler, Unexpected_Handler, Unexpected_Handler, Unexpected_Handler, Unexpected_Handler,
    Unexpected_Handler, Unexpected_Handler, Unexpected_Handler,
    EthernetISR,          /* 13 */
};

void Reset_Handler(void)
{
    /* The FPU, before any code that may use it (CPACR: CP10 and CP11). */
    *(volatile uint32_t *)0xE000ED88UL |= 0xFUL << 20;
    __asm volatile("dsb\n isb" ::: "memory");

    /* The data's initial values from flash, and the bss cleared: their
     * sizes from the linker's symbols' addresses. */
    {
        size_t n_data = ((uintptr_t)_edata - (uintptr_t)_sdata) / sizeof(uint32_t);
        size_t n_bss = ((uintptr_t)_ebss - (uintptr_t)_sbss) / sizeof(uint32_t);

        for (size_t i = 0; i < n_data; i++) {
            _sdata[i] = _sidata[i];
        }
        for (size_t i = 0; i < n_bss; i++) {
            _sbss[i] = 0;
        }
    }
    /* Faults of their own rather than all as hard faults. */
    *(volatile uint32_t *)0xE000ED24UL |= (1UL << 16) | (1UL << 17) | (1UL << 18);   /* SHCSR */
    board_init();
    board_exit(main());
}

/* FreeRTOS's hooks (FreeRTOSConfig.h). */
void vAssertCalled(const char *file, int line);
void vAssertCalled(const char *file, int line)
{
    (void)line;
    board_write("board: assert in ", 17);
    fault(file, 95);
}

void vApplicationMallocFailedHook(void);
void vApplicationMallocFailedHook(void)
{
    fault("FreeRTOS's heap is full", 96);
}

/* The signature is FreeRTOS's. */
void vApplicationStackOverflowHook(void *task, char *name);
// cppcheck-suppress constParameterPointer
void vApplicationStackOverflowHook(void *task, char *name)
{
    (void)task;
    board_write("board: stack overflow in ", 25);
    fault(name, 97);
}
