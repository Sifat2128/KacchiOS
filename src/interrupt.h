/* interrupt.h - helpers to enable/disable CPU interrupts (critical sections) */
#ifndef INTERRUPT_H
#define INTERRUPT_H

#include "types.h"

static inline void irq_enable(void)  { __asm__ volatile ("sti" ::: "memory"); }
static inline void irq_disable(void) { __asm__ volatile ("cli" ::: "memory"); }

/* Save EFLAGS and disable interrupts. Pair with irq_restore(). Nestable. */
static inline uint32_t irq_save(void) {
    uint32_t flags;
    __asm__ volatile ("pushf; pop %0; cli" : "=r"(flags) :: "memory");
    return flags;
}
static inline void irq_restore(uint32_t flags) {
    __asm__ volatile ("push %0; popf" :: "r"(flags) : "memory", "cc");
}

#endif
