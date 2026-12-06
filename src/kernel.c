/* kernel.c - kernel entry. After setup, kmain becomes the NULL PROCESS (pid 0). */
#include "types.h"
#include "serial.h"
#include "kprintf.h"
#include "memory.h"
#include "process.h"
#include "scheduler.h"
#include "timer.h"
#include "idt.h"
#include "interrupt.h"
#include "shell.h"

void kmain(void) {
    serial_init();

    kprintf("\n");
    kprintf("========================================\n");
    kprintf("    kacchiOS - Minimal Baremetal OS\n");
    kprintf("========================================\n");

    mem_init();
    kprintf("[boot] memory manager ready (heap 4 MB + stack pool 1 MB)\n");
    process_init();
    kprintf("[boot] process manager ready (null process = pid 0)\n");
    scheduler_init();
    kprintf("[boot] scheduler ready (%s, quantum %u ticks)\n", scheduler_policy_name(), scheduler_get_quantum());
    idt_init();
    timer_init(TIMER_HZ);
    kprintf("[boot] timer started at %u Hz\n", TIMER_HZ);

    process_create("shell", shell_main, NULL, 1, 16384);

    /* From here on kmain IS the null process: it only runs when nothing else
     * is READY, and simply halts the CPU until the next interrupt. */
    irq_enable();
    for (;;) __asm__ volatile ("hlt");
}
