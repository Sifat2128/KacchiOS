/* process.c - process table, creation, state transitions, termination, IPC */
#include "process.h"
#include "scheduler.h"
#include "memory.h"
#include "timer.h"
#include "interrupt.h"
#include "kprintf.h"
#include "string.h"

pcb_t  proc_table[MAX_PROCS];
pcb_t* current_proc = &proc_table[0];

/* ------------------------------------------------------------- lifecycle */

void process_init(void) {
    memset(proc_table, 0, sizeof(proc_table));
    /* pid 0 = the null process: it adopts the boot context and boot stack. */
    pcb_t* p = &proc_table[0];
    p->pid = 0;
    strcpy(p->name, "null");
    p->state = PROC_CURRENT;
    p->prio = p->eff_prio = PRIO_NULL;
    p->parent = -1;
    p->reaped = 1;               /* nothing to free */
    current_proc = p;
}

/* First code every new process runs. Entered via the fake frame that
 * process_create() builds, so it runs with interrupts still disabled. */
static void proc_start(void) {
    process_reap();
    irq_enable();
    pcb_t* p = current_proc;
    p->entry(p->arg);
    process_exit(0);
}

int process_create(const char* name, void (*entry)(void*), void* arg, int prio, uint32_t stack_size) {
    if (!entry) return -1;
    if (prio < PRIO_HIGHEST) prio = PRIO_HIGHEST;
    if (prio > PRIO_LOWEST)  prio = PRIO_LOWEST;
    if (stack_size < 4096) stack_size = DEFAULT_STACK;

    process_reap();                          /* free zombie slots first */
    uint32_t flags = irq_save();

    int slot = -1;
    for (int i = 1; i < MAX_PROCS; i++) {
        if (proc_table[i].state == PROC_UNUSED ||
            (proc_table[i].state == PROC_TERMINATED && proc_table[i].reaped)) { slot = i; break; }
    }
    if (slot < 0) { irq_restore(flags); return -1; }

    void* stk = stack_alloc(stack_size, slot);
    if (!stk) { irq_restore(flags); return -1; }
    uint32_t real_size = (uint32_t)stack_size_of(stk);

    pcb_t* p = &proc_table[slot];
    memset(p, 0, sizeof(*p));
    p->pid = slot;
    strncpy(p->name, name ? name : "proc", PROC_NAME_LEN - 1);
    p->prio = p->eff_prio = prio;
    p->stack_base = stk;
    p->stack_size = real_size;
    p->entry = entry;
    p->arg = arg;
    p->parent = current_proc->pid;
    p->created_at = timer_ticks();
    *(uint32_t*)stk = STACK_CANARY;          /* overflow detector at the bottom */

    /* Build the initial context so context_switch() "returns" into proc_start().
     * Layout, low -> high address (what context_switch pops):
     *   edi esi ebx ebp eflags | ret=proc_start | fake return address
     * The fake return slot sits at address = 12 (mod 16) so the C ABI sees a
     * 16-byte aligned stack at function entry. */
    uint32_t top = (uint32_t)stk + real_size;
    uint32_t* sp = (uint32_t*)(top - 4);     /* top-4 is 12 mod 16 */
    *sp = 0;                                 /* fake return address of proc_start */
    *--sp = (uint32_t)proc_start;            /* ret target */
    *--sp = 0x002;                           /* eflags (IF=0; proc_start enables) */
    *--sp = 0;                               /* ebp */
    *--sp = 0;                               /* ebx */
    *--sp = 0;                               /* esi */
    *--sp = 0;                               /* edi */
    p->esp = (uint32_t)sp;

    p->queue_seq = scheduler_next_seq();
    p->state = PROC_READY;                   /* UNUSED -> READY */
    irq_restore(flags);
    return slot;
}

void process_exit(int code) {
    irq_disable();
    pcb_t* p = current_proc;
    p->exit_code = code;
    p->state = PROC_TERMINATED;              /* CURRENT -> TERMINATED */
    schedule();                              /* never returns */
    for (;;) __asm__ volatile ("hlt");
}

/* Release stack + heap of every TERMINATED process that is not running. */
void process_reap(void) {
    for (int i = 1; i < MAX_PROCS; i++) {
        pcb_t* p = &proc_table[i];
        if (p->state != PROC_TERMINATED || p->reaped || p == current_proc) continue;
        uint32_t heap = mem_pid_heap_bytes(i);
        int blocks = mem_free_all_for_pid(i);
        stack_free_for_pid(i);
        p->reaped = 1;
        p->esp = 0;
        kprintf("\n[kernel] reaped pid %d '%s' (exit %d): stack %u B + %d heap block(s) / %u B released\n",
                i, p->name, p->exit_code, p->stack_size, blocks, heap);
    }
}

int process_kill(int pid) {
    if (pid <= 0 || pid >= MAX_PROCS) return pid == 0 ? -2 : -1;
    pcb_t* p = &proc_table[pid];
    if (p->state == PROC_UNUSED || p->state == PROC_TERMINATED) return -1;
    if (p == current_proc) process_exit(-1);
    uint32_t flags = irq_save();
    p->exit_code = -1;
    p->state = PROC_TERMINATED;
    irq_restore(flags);
    process_reap();
    return 0;
}

void process_sleep(uint32_t ticks) {
    if (ticks == 0) { yield(); return; }
    uint32_t flags = irq_save();
    current_proc->wake_tick = timer_ticks() + ticks;
    current_proc->state = PROC_SLEEPING;     /* CURRENT -> SLEEPING */
    schedule();
    irq_restore(flags);
}

/* ------------------------------------------------------ utility functions */

int process_getpid(void)  { return current_proc->pid; }
int process_getppid(void) { return current_proc->parent; }

pcb_t* process_get(int pid) {
    if (pid < 0 || pid >= MAX_PROCS) return NULL;
    pcb_t* p = &proc_table[pid];
    return p->state == PROC_UNUSED ? NULL : p;
}

proc_state_t process_get_state(int pid) {
    pcb_t* p = process_get(pid);
    return p ? p->state : PROC_UNUSED;
}

const char* process_get_name(int pid) {
    pcb_t* p = process_get(pid);
    return p ? p->name : NULL;
}

int process_get_priority(int pid) {
    pcb_t* p = process_get(pid);
    return p ? p->prio : -1;
}

int process_set_priority(int pid, int prio) {
    pcb_t* p = process_get(pid);
    if (!p || pid == 0 || p->state == PROC_TERMINATED) return -1;
    if (prio < PRIO_HIGHEST) prio = PRIO_HIGHEST;
    if (prio > PRIO_LOWEST)  prio = PRIO_LOWEST;
    uint32_t flags = irq_save();
    p->prio = p->eff_prio = prio;
    irq_restore(flags);
    return 0;
}

int process_find_by_name(const char* name) {
    for (int i = 0; i < MAX_PROCS; i++)
        if (proc_table[i].state != PROC_UNUSED && strcmp(proc_table[i].name, name) == 0) return i;
    return -1;
}

int process_count_state(proc_state_t st) {
    int n = 0;
    for (int i = 0; i < MAX_PROCS; i++) if (proc_table[i].state == st) n++;
    return n;
}

const char* process_state_name(proc_state_t st) {
    switch (st) {
        case PROC_UNUSED:     return "UNUSED";
        case PROC_CURRENT:    return "CURRENT";
        case PROC_READY:      return "READY";
        case PROC_TERMINATED: return "TERMINATED";
        case PROC_BLOCKED:    return "BLOCKED";
        case PROC_SLEEPING:   return "SLEEPING";
    }
    return "?";
}

void process_list(void) {
    kprintf("PID PPID NAME             STATE       EFF BASE CPU   WAIT  RUNS  STACK   HEAP\n");
    for (int i = 0; i < MAX_PROCS; i++) {
        pcb_t* p = &proc_table[i];
        if (p->state == PROC_UNUSED) continue;
        kprintf("%-3d %-4d %-16s %-11s ", p->pid, p->parent, p->name, process_state_name(p->state));
        if (i == 0) kprintf("%-3s %-4s ", "-", "idle");
        else        kprintf("%-3d %-4d ", p->eff_prio, p->prio);
        kprintf("%-5u %-5u %-5u %-7u %u\n", p->cpu_ticks, p->wait_total, p->dispatches,
                p->reaped && i ? 0 : p->stack_size, p->reaped ? 0 : mem_pid_heap_bytes(i));
    }
}


/* ------------------------------------------------------------------- IPC */

int ipc_send(int pid, int value, const char* text) {
    pcb_t* t = process_get(pid);
    if (!t || t->state == PROC_TERMINATED) return -1;
    uint32_t flags = irq_save();
    if (t->mb_count >= MBOX_SIZE) { irq_restore(flags); return -2; }
    message_t* m = &t->mbox[(t->mb_head + t->mb_count) % MBOX_SIZE];
    m->sender = current_proc->pid;
    m->value = value;
    memset(m->text, 0, sizeof(m->text));
    if (text) strncpy(m->text, text, sizeof(m->text) - 1);
    t->mb_count++;
    if (t->state == PROC_BLOCKED) {          /* BLOCKED -> READY */
        t->state = PROC_READY;
        t->wait_ticks = 0;
        t->queue_seq = scheduler_next_seq();
    }
    irq_restore(flags);
    return 0;
}

int ipc_try_receive(message_t* out) {
    pcb_t* p = current_proc;
    uint32_t flags = irq_save();
    if (p->mb_count == 0) { irq_restore(flags); return -1; }
    *out = p->mbox[p->mb_head];
    p->mb_head = (p->mb_head + 1) % MBOX_SIZE;
    p->mb_count--;
    irq_restore(flags);
    return 0;
}

int ipc_receive(message_t* out) {
    for (;;) {
        if (ipc_try_receive(out) == 0) return 0;
        uint32_t flags = irq_save();
        if (current_proc->mb_count == 0) {
            current_proc->state = PROC_BLOCKED;   /* CURRENT -> BLOCKED */
            schedule();
        }
        irq_restore(flags);
    }
}


