/* idt.c - IDT setup, timer gate and CPU-exception handling */
#include "idt.h"
#include "process.h"
#include "kprintf.h"

struct idt_entry {
    uint16_t off_lo;
    uint16_t sel;
    uint8_t  zero;
    uint8_t  flags;
    uint16_t off_hi;
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

static struct idt_entry idt[256];
extern uint32_t exc_table[32];
extern void irq0_stub(void);

static void set_gate(int n, uint32_t handler, uint16_t sel) {
    idt[n].off_lo = handler & 0xFFFF;
    idt[n].sel    = sel;
    idt[n].zero   = 0;
    idt[n].flags  = 0x8E;                /* present, ring0, 32-bit interrupt gate */
    idt[n].off_hi = (handler >> 16) & 0xFFFF;
}

void idt_init(void) {
    uint16_t cs;
    __asm__ volatile ("mov %%cs, %0" : "=r"(cs));   /* reuse the bootloader's flat code segment */

    for (int i = 0; i < 32; i++) set_gate(i, exc_table[i], cs);
    set_gate(32, (uint32_t)irq0_stub, cs);

    struct idt_ptr p = { sizeof(idt) - 1, (uint32_t)idt };
    __asm__ volatile ("lidt %0" :: "m"(p));
}

static const char* exc_names[32] = {
    "Divide by zero", "Debug", "NMI", "Breakpoint", "Overflow", "Bound range",
    "Invalid opcode", "Device not available", "Double fault", "Coprocessor overrun",
    "Invalid TSS", "Segment not present", "Stack fault", "General protection",
    "Page fault", "Reserved", "x87 FP", "Alignment check", "Machine check",
    "SIMD FP", "Virtualization", "?", "?", "?", "?", "?", "?", "?", "?", "?", "?", "?"
};

/* A faulting user process is terminated; the kernel (null process) halts. */
void exception_handler(uint32_t vec) {
    pcb_t* p = current_proc;
    kprintf("\n[kernel] CPU EXCEPTION %u (%s) in pid %d '%s'\n",
            vec, vec < 32 ? exc_names[vec] : "?", p->pid, p->name);
    if (p->pid != 0) {
        kprintf("[kernel] terminating faulting process\n");
        process_exit(-3);
    }
    kprintf("[kernel] fatal - system halted\n");
    for (;;) __asm__ volatile ("cli; hlt");
}
