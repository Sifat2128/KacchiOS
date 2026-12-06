/* timer.c - PIC remap + PIT programming + tick handler */
#include "timer.h"
#include "scheduler.h"
#include "io.h"

static volatile uint32_t ticks = 0;

uint32_t timer_ticks(void) { return ticks; }

void timer_init(uint32_t hz) {
    /* remap PIC: IRQ0-7 -> vectors 0x20-0x27, IRQ8-15 -> 0x28-0x2F */
    outb(0x20, 0x11); outb(0xA0, 0x11);
    outb(0x21, 0x20); outb(0xA1, 0x28);
    outb(0x21, 0x04); outb(0xA1, 0x02);
    outb(0x21, 0x01); outb(0xA1, 0x01);
    outb(0x21, 0xFE);                    /* unmask only IRQ0 (timer) */
    outb(0xA1, 0xFF);

    uint32_t div = 1193182u / hz;
    outb(0x43, 0x36);                    /* channel 0, lobyte/hibyte, square wave */
    outb(0x40, div & 0xFF);
    outb(0x40, (div >> 8) & 0xFF);
}

/* Runs inside the IRQ0 stub, interrupts disabled. */
void timer_irq_handler(void) {
    outb(0x20, 0x20);                    /* EOI first: we may switch away and not return soon */
    ticks++;
    scheduler_tick();
}
