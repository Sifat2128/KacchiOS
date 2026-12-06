/* shell.c - command interpreter + demo workloads for testing the OS */
#include "shell.h"
#include "types.h"
#include "serial.h"
#include "string.h"
#include "kprintf.h"
#include "memory.h"
#include "process.h"
#include "scheduler.h"
#include "timer.h"

#define MAX_LINE 96
#define MAX_ARGS 8
#define SLOTS    16

/* ====================================================== demo workloads == */

/* Wait for the next timer tick (burns ~10 ms of CPU). */
static void burn_one_tick(void) {
    uint32_t t = timer_ticks();
    while (timer_ticks() == t) { }
}

/* arg = (units << 8) | letter. Prints its letter once per tick of CPU used,
 * so the output shows exactly how the scheduler interleaves processes. */
static void worker(void* arg) {
    uint32_t a = (uint32_t)arg;
    char ch = (char)(a & 0xFF);
    uint32_t units = a >> 8;
    for (uint32_t i = 0; i < units; i++) {
        burn_one_tick();
        serial_putc(ch);
    }
    kprintf("(%c done)", ch);
}

/* Allocates memory and exits WITHOUT freeing it: the kernel must reclaim it. */
static void leaker(void* arg) {
    (void)arg;
    for (int i = 0; i < 10; i++) kmalloc(1000 + i * 100);
    kprintf("\n[leaker pid %d] allocated 10 blocks, heap held = %u bytes, now exiting without free()\n",
            process_getpid(), mem_pid_heap_bytes(process_getpid()));
}

static void crasher(void* arg) {
    (void)arg;
    kprintf("\n[crasher] about to divide by zero...\n");
    volatile int zero = 0;
    volatile int x = 10 / zero;
    (void)x;
}

static int deep(int n) {
    volatile char pad[256];
    for (int i = 0; i < 256; i++) pad[i] = (char)n;
    if (n <= 0) return pad[0];
    return deep(n - 1) + pad[10];
}
static void overflower(void* arg) {
    (void)arg;
    kprintf("\n[overflower] recursing past the end of my 4 KB stack...\n");
    deep(20);                       /* ~5.4 KB of frames on a 4 KB stack (guard page absorbs it) */
    for (;;) yield();               /* scheduler's canary check will catch it */
}

/* IPC demo: consumer blocks in ipc_receive(); producer sends 5 messages. */
static void consumer(void* arg) {
    (void)arg;
    message_t m;
    for (int i = 0; i < 5; i++) {
        ipc_receive(&m);            /* BLOCKED until a message arrives */
        kprintf("\n[consumer] got #%d from pid %d: \"%s\"", m.value, m.sender, m.text);
    }
    kprintf("\n[consumer] done\n");
}
static void producer(void* arg) {
    int target = (int)(uint32_t)arg;
    static const char* words[5] = { "hello", "from", "kacchiOS", "IPC", "bye" };
    for (int i = 0; i < 5; i++) {
        process_sleep(20);
        kprintf("\n[producer] sending #%d", i + 1);
        ipc_send(target, i + 1, words[i]);
    }
}

/* ==================================================== heap test slots == */
static void* slots[SLOTS];

static void memtest(void) {
    kprintf("--- memory manager self-test ---\n");
    void* p[8];
    mem_stats_t before, after;
    mem_get_stats(&before);
    for (int i = 0; i < 8; i++) p[i] = kmalloc(100 * (i + 1));
    kprintf("allocated 8 blocks (100..800 B), heap check: %s\n", mem_heap_check() ? "FAIL" : "ok");
    kfree(p[1]); kfree(p[3]); kfree(p[5]);
    mem_stats_t mid; mem_get_stats(&mid);
    kprintf("freed 3 alternating blocks -> %u free blocks, fragmentation ~%u%%\n", mid.free_blocks, mid.frag_percent);
    kfree(p[2]); kfree(p[4]);
    mem_get_stats(&mid);
    kprintf("freed neighbours   -> %u free blocks (coalescing merged them)\n", mid.free_blocks);
    kprintf("double free of p[2] returns %d (expected -2)\n", kfree(p[2]));
    kprintf("invalid free returns %d (expected -1)\n", kfree((void*)0x1234));
    kfree(p[0]); kfree(p[6]); kfree(p[7]);
    mem_get_stats(&after);
    kprintf("all freed -> %u free block(s), used %u B (was %u B): %s\n", after.free_blocks, after.heap_used,
            before.heap_used, (after.heap_used == before.heap_used && after.free_blocks == before.free_blocks) ? "PASS" : "FAIL");
    void* s = stack_alloc(10000, 99);
    uint32_t ssz = (uint32_t)stack_size_of(s);
    int sr = stack_free(s);
    kprintf("stack_alloc(10000) -> %p (%u B, page-rounded), stack_free -> %d\n", s, ssz, sr);
    kprintf("heap check: %s\n", mem_heap_check() ? "FAIL" : "ok");
}

/* ========================================================== commands == */

static void spawn_worker(char ch, int prio, int units) {
    char name[PROC_NAME_LEN] = "work_?";
    name[5] = ch;
    int pid = process_create(name, worker, (void*)(uint32_t)((units << 8) | (uint8_t)ch), prio, DEFAULT_STACK);
    if (pid < 0) kprintf("cannot create process (table or memory full)\n");
}

static void cmd_help(void) {
    kprintf("Processes : ps | spawn <letter> <prio 0-7> <ticks> | kill <pid> | prio <pid> <p> | wait\n");
    kprintf("Scheduler : quantum [n] | policy [rr|prio] | aging [on|off|<interval>]\n");
    kprintf("Memory    : mem | heap | malloc <bytes> | free <slot> | fit [first|best] | memtest | leak\n");
    kprintf("Demos     : demo rr | demo prio | demo aging | ipc | crash | overflow\n");
    kprintf("Other     : uptime | help\n");
}

static void cmd_wait(void) {      /* wait until every user process has finished (null process is always READY) */
    while (process_count_state(PROC_READY) - 1 + process_count_state(PROC_SLEEPING) +
           process_count_state(PROC_BLOCKED) > 0) process_sleep(5);
}

static void cmd_demo(const char* what) {
    if (!strcmp(what, "rr")) {
        kprintf("3 equal-priority workers A,B,C, 15 ticks each, quantum=%u: expect rotation.\n", scheduler_get_quantum());
        spawn_worker('A', 4, 15); spawn_worker('B', 4, 15); spawn_worker('C', 4, 15);
    } else if (!strcmp(what, "prio")) {
        kprintf("A(prio 6), B(prio 3), C(prio 0), aging OFF: expect C first, then B, then A.\n");
        scheduler_set_aging(0, 0);
        spawn_worker('A', 6, 12); spawn_worker('B', 3, 12); spawn_worker('C', 0, 12);
        cmd_wait();
        scheduler_set_aging(1, 0);
        kprintf("\n(aging re-enabled)\n");
        return;
    } else if (!strcmp(what, "aging")) {
        kprintf("H1,H2 (prio 1) hog the CPU for 120 ticks; L (prio 6) is starved - unless aging is on.\n");
        kprintf("aging is currently %s (interval %u). Watch 'L' appear early with aging on.\n",
                scheduler_aging_enabled() ? "ON" : "OFF", scheduler_aging_interval());
        spawn_worker('H', 1, 120); spawn_worker('h', 1, 120); spawn_worker('L', 6, 20);
    } else {
        kprintf("usage: demo rr|prio|aging\n");
    }
}

static void execute(int argc, char** argv) {
    if (argc == 0) return;
    const char* c = argv[0];

    if (!strcmp(c, "help")) cmd_help();
    else if (!strcmp(c, "ps")) process_list();
    else if (!strcmp(c, "mem")) mem_print_stats();
    else if (!strcmp(c, "heap")) mem_dump_heap();
    else if (!strcmp(c, "memtest")) memtest();
    else if (!strcmp(c, "uptime")) kprintf("%u ticks (%u.%02u s), %u context switches\n", timer_ticks(),
                                           timer_ticks() / TIMER_HZ, timer_ticks() % TIMER_HZ, scheduler_switch_count());
    else if (!strcmp(c, "wait")) cmd_wait();
    else if (!strcmp(c, "spawn") && argc >= 4) spawn_worker(argv[1][0], atoi(argv[2]), atoi(argv[3]));
    else if (!strcmp(c, "kill") && argc >= 2) {
        int r = process_kill(atoi(argv[1]));
        if (r == 0) kprintf("killed %s\n", argv[1]);
        else if (r == -2) kprintf("cannot kill the null process\n");
        else kprintf("no such process\n");
    }
    else if (!strcmp(c, "prio") && argc >= 3) {
        if (process_set_priority(atoi(argv[1]), atoi(argv[2])) == 0) kprintf("ok\n");
        else kprintf("cannot change priority\n");
    }
    else if (!strcmp(c, "quantum")) {
        if (argc >= 2) scheduler_set_quantum((uint32_t)atoi(argv[1]));
        kprintf("quantum = %u ticks (%u ms)\n", scheduler_get_quantum(), scheduler_get_quantum() * 1000 / TIMER_HZ);
    }
    else if (!strcmp(c, "policy")) {
        if (argc >= 2) scheduler_set_policy(!strcmp(argv[1], "rr") ? SCHED_RR : SCHED_PRIORITY);
        kprintf("policy = %s\n", scheduler_policy_name());
    }
    else if (!strcmp(c, "aging")) {
        if (argc >= 2) {
            if (!strcmp(argv[1], "on")) scheduler_set_aging(1, 0);
            else if (!strcmp(argv[1], "off")) scheduler_set_aging(0, 0);
            else scheduler_set_aging(1, (uint32_t)atoi(argv[1]));
        }
        kprintf("aging = %s, interval = %u ticks\n", scheduler_aging_enabled() ? "on" : "off", scheduler_aging_interval());
    }
    else if (!strcmp(c, "fit")) {
        if (argc >= 2) mem_set_policy(!strcmp(argv[1], "first") ? FIT_FIRST : FIT_BEST);
        kprintf("fit policy = %s\n", mem_get_policy() == FIT_BEST ? "best-fit" : "first-fit");
    }
    else if (!strcmp(c, "malloc") && argc >= 2) {
        int i = 0;
        while (i < SLOTS && slots[i]) i++;
        if (i == SLOTS) { kprintf("all slots used\n"); return; }
        slots[i] = kmalloc((size_t)atoi(argv[1]));
        if (slots[i]) kprintf("slot %d = %p\n", i, slots[i]);
        else kprintf("out of memory\n");
    }
    else if (!strcmp(c, "free") && argc >= 2) {
        int i = atoi(argv[1]);
        if (i < 0 || i >= SLOTS || !slots[i]) { kprintf("empty slot\n"); return; }
        kprintf("kfree -> %d\n", kfree(slots[i]));
        slots[i] = NULL;
    }
    else if (!strcmp(c, "leak")) {
        process_create("leaker", leaker, NULL, 3, DEFAULT_STACK);
    }
    else if (!strcmp(c, "demo") && argc >= 2) cmd_demo(argv[1]);
    else if (!strcmp(c, "ipc")) {
        int cons = process_create("consumer", consumer, NULL, 3, DEFAULT_STACK);
        if (cons > 0) process_create("producer", producer, (void*)(uint32_t)cons, 3, DEFAULT_STACK);
    }
    else if (!strcmp(c, "crash")) process_create("crasher", crasher, NULL, 3, DEFAULT_STACK);
    else if (!strcmp(c, "overflow")) process_create("overflower", overflower, NULL, 3, 4096);
    else kprintf("unknown command '%s' (try 'help')\n", c);
}

/* ======================================================= shell process == */

void shell_main(void* arg) {
    (void)arg;
    char line[MAX_LINE];
    char* argv[MAX_ARGS];

    kprintf("\nType 'help' for commands.\n");
    for (;;) {
        kprintf("kacchiOS> ");
        int pos = 0;
        for (;;) {
            if (!serial_available()) { process_sleep(1); continue; }   /* SLEEPING, not busy-waiting */
            char c = serial_getc();
            if (c == '\r' || c == '\n') { line[pos] = '\0'; serial_puts("\n"); break; }
            else if ((c == '\b' || c == 0x7F) && pos > 0) { pos--; serial_puts("\b \b"); }
            else if (c >= 32 && c < 127 && pos < MAX_LINE - 1) { line[pos++] = c; serial_putc(c); }
        }
        int argc = 0;
        char* p = line;
        while (*p && argc < MAX_ARGS) {
            while (*p == ' ') *p++ = '\0';
            if (!*p) break;
            argv[argc++] = p;
            while (*p && *p != ' ') p++;
        }
        execute(argc, argv);
    }
}
