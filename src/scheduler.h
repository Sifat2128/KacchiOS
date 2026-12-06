/* scheduler.h - kacchiOS scheduler
 *
 * Policy (default): PRIORITY with ROUND-ROBIN among equal priorities, preemptive.
 *   - lower priority number = more important
 *   - each process runs for at most `quantum` timer ticks (default 5 x 10 ms)
 *   - a READY process with a strictly better priority preempts the running one
 *   - AGING: a READY process that waits `aging_interval` ticks gets +1 priority
 *     (eff_prio--) so low-priority processes cannot starve; the boost is reset
 *     when the process gets the CPU.
 * Alternative policy: pure ROUND-ROBIN (ignores priorities).
 */
#ifndef SCHEDULER_H
#define SCHEDULER_H

#include "types.h"

typedef enum { SCHED_RR = 0, SCHED_PRIORITY = 1 } sched_policy_t;

#define DEFAULT_QUANTUM        5     /* ticks */
#define DEFAULT_AGING_INTERVAL 20    /* ticks of waiting per priority boost */

void scheduler_init(void);
void schedule(void);                 /* pick next + context switch; call with IRQs OFF */
void scheduler_tick(void);           /* called from the timer interrupt every tick */
void yield(void);                    /* voluntarily give up the CPU */

void scheduler_set_quantum(uint32_t ticks);
uint32_t scheduler_get_quantum(void);
void scheduler_set_policy(sched_policy_t p);
sched_policy_t scheduler_get_policy(void);
const char* scheduler_policy_name(void);
void scheduler_set_aging(int enabled, uint32_t interval);
int  scheduler_aging_enabled(void);
uint32_t scheduler_aging_interval(void);
uint32_t scheduler_switch_count(void);
uint32_t scheduler_next_seq(void);   /* stamp for 'join the back of the ready queue' */

/* assembly (switch.S): save callee-saved regs + eflags on the old stack,
 * store esp in *old_esp, load new_esp, restore regs, ret. */
void context_switch(uint32_t* old_esp, uint32_t new_esp);

#endif
