/* scheduler.c - priority + round-robin scheduler with aging and context switch */
#include "scheduler.h"
#include "process.h"
#include "timer.h"
#include "interrupt.h"
#include "kprintf.h"

static sched_policy_t policy         = SCHED_PRIORITY;
static uint32_t       quantum        = DEFAULT_QUANTUM;
static int            aging_on       = 1;
static uint32_t       aging_interval = DEFAULT_AGING_INTERVAL;
static uint32_t       seq_counter    = 0;       /* ready-queue ordering */
static uint32_t       switches       = 0;

void scheduler_init(void) {
    policy = SCHED_PRIORITY;
    quantum = DEFAULT_QUANTUM;
    aging_on = 1;
    aging_interval = DEFAULT_AGING_INTERVAL;
}

void scheduler_set_quantum(uint32_t t) { quantum = t ? t : 1; }
uint32_t scheduler_get_quantum(void)   { return quantum; }
void scheduler_set_policy(sched_policy_t p) { policy = p; }
sched_policy_t scheduler_get_policy(void)   { return policy; }
const char* scheduler_policy_name(void) {
    return policy == SCHED_RR ? "round-robin" : "priority + round-robin";
}
void scheduler_set_aging(int on, uint32_t interval) {
    aging_on = on;
    if (interval) aging_interval = interval;
}
int  scheduler_aging_enabled(void)  { return aging_on; }
uint32_t scheduler_aging_interval(void) { return aging_interval; }
uint32_t scheduler_switch_count(void)   { return switches; }
uint32_t scheduler_next_seq(void)       { return ++seq_counter; }

/* Choose the next process.
 * The READY processes form a conceptual queue ordered by queue_seq (the
 * process that has been waiting longest is first). A process whose quantum
 * expired or that yielded is re-stamped and goes to the back, giving
 * round-robin; a process preempted by a higher priority keeps its stamp and
 * so stays at the front of its priority level.
 *   SCHED_PRIORITY : best (lowest) eff_prio wins, ties -> earliest queue_seq
 *   SCHED_RR       : earliest queue_seq wins, priorities ignored
 * The null process is chosen only when nothing else is READY. */
static pcb_t* pick_next(void) {
    pcb_t* best = NULL;
    for (int i = 1; i < MAX_PROCS; i++) {
        pcb_t* p = &proc_table[i];
        if (p->state != PROC_READY) continue;
        if (!best) { best = p; continue; }
        if (policy == SCHED_PRIORITY && p->eff_prio != best->eff_prio) {
            if (p->eff_prio < best->eff_prio) best = p;
        } else if (p->queue_seq < best->queue_seq) {
            best = p;
        }
    }
    return best ? best : &proc_table[0];
}

/* Core dispatcher. Must be called with interrupts disabled. */
void schedule(void) {
    pcb_t* prev = current_proc;

    /* stack overflow detection */
    if (prev->stack_base && *(uint32_t*)prev->stack_base != STACK_CANARY &&
        prev->state != PROC_TERMINATED) {
        kprintf("\n[kernel] STACK OVERFLOW in pid %d '%s' - terminating it\n", prev->pid, prev->name);
        prev->exit_code = -2;
        prev->state = PROC_TERMINATED;
    }

    if (prev->state == PROC_CURRENT) {
        prev->state = PROC_READY;                                 /* CURRENT -> READY */
        if (prev->quantum_left == 0)                              /* quantum used up / yield: */
            prev->queue_seq = ++seq_counter;                      /*   go to the back of the line */
    }

    /* An aging boost lasts for one time slice: once the slice is used up (or the
     * process blocks/sleeps/exits) it falls back to its base priority. */
    if (prev->quantum_left == 0 || prev->state != PROC_READY) prev->eff_prio = prev->prio;

    pcb_t* next = pick_next();
    next->state = PROC_CURRENT;                                   /* READY -> CURRENT */
    if (next->quantum_left == 0) next->quantum_left = quantum;   /* fresh slice (keep leftovers after preemption) */
    next->wait_ticks = 0;
    next->dispatches++;

    if (next == prev) return;

    current_proc = next;
    switches++;
    context_switch(&prev->esp, next->esp);
    /* ---- we are back: some later schedule() switched to us ---- */
    process_reap();
}

void yield(void) {
    uint32_t flags = irq_save();
    current_proc->quantum_left = 0;          /* give up the rest of the slice */
    schedule();
    irq_restore(flags);
}

/* Called from the timer ISR (interrupts are off). */
void scheduler_tick(void) {
    uint32_t now = timer_ticks();
    pcb_t* cur = current_proc;
    cur->cpu_ticks++;

    int best_ready_prio = 1000;
    int any_ready = 0;

    for (int i = 0; i < MAX_PROCS; i++) {
        pcb_t* p = &proc_table[i];

        if (p->state == PROC_SLEEPING && (int32_t)(now - p->wake_tick) >= 0) {
            p->state = PROC_READY;                                /* SLEEPING -> READY */
            p->wait_ticks = 0;
            p->queue_seq = ++seq_counter;
        }
        if (p->state == PROC_READY) {
            p->wait_total++;
            if (i != 0) {
                p->wait_ticks++;
                /* AGING: waiting long enough improves priority */
                if (aging_on && policy == SCHED_PRIORITY &&
                    p->wait_ticks >= aging_interval && p->eff_prio > PRIO_HIGHEST) {
                    p->eff_prio--;
                    p->wait_ticks = 0;
                }
                if (p->eff_prio < best_ready_prio) best_ready_prio = p->eff_prio;
            }
            any_ready = 1;
        }
    }

    if (cur->quantum_left > 0) cur->quantum_left--;

    int need = 0;
    if (cur->pid == 0)                          need = any_ready;           /* idle yields at once */
    else if (cur->quantum_left == 0)            need = 1;                   /* quantum expired     */
    else if (policy == SCHED_PRIORITY && best_ready_prio < cur->eff_prio) need = 1; /* preemption */

    if (need) schedule();
}
