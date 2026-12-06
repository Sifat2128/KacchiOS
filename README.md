# kacchiOS - Memory Manager, Process Manager & Scheduler

**RUET CSE 3202 (Operating Systems Sessional) - Lab Project, Session 2022-23**
Team: `Series_XX_Section_X_Group_XX`  *(fill in team name and members)*

kacchiOS is a minimal bare-metal x86 (32-bit) OS. On top of the provided boot code and
serial driver we implemented three components: a **memory manager**, a **process manager**
and a **preemptive scheduler**, plus a small interactive shell used to demonstrate and test them.

## Build & run

```bash
sudo apt-get install build-essential gcc-multilib qemu-system-x86   # Ubuntu/Debian
cd src
make            # builds kernel.elf
make run        # boots in QEMU, serial console on your terminal  (quit: Ctrl-A then X)
```

## Source map

| File | Role |
|------|------|
| `memory.c/.h`    | Heap allocator + stack-pool allocator |
| `process.c/.h`   | Process table (PCB), create / exit / kill / reap, states, utility functions, IPC |
| `scheduler.c/.h` | Scheduling policy, aging, quantum, `schedule()`, timer tick hook |
| `switch.S`       | `context_switch`, timer-IRQ stub, CPU-exception stubs |
| `timer.c/.h`     | PIC remap + PIT at 100 Hz (1 tick = 10 ms) |
| `idt.c/.h`       | IDT, exception handler (faulting process is terminated) |
| `kprintf.c/.h`   | `printf` for the serial console |
| `shell.c/.h`     | Interactive shell + demo workloads (runs as a normal process) |
| `kernel.c`       | Boot sequence; `kmain` becomes the **null process (pid 0)** |
| `boot.S, serial.c, string.c, io.h, types.h, link.ld` | Provided base (small additions: `serial_available()`, `memset/memcpy/strncpy/atoi`) |

## Design summary

### Memory manager (`memory.c`)
* **Heap (4 MB)** - variable-size blocks with 16-byte headers kept in physical order
  (`size`, `prev`, `owner pid`, `used`, magic). `kmalloc` / `kfree`.
  * Block **splitting**, and **immediate coalescing** with both neighbours on free (O(1)).
  * Selectable **first-fit / best-fit** (`fit first|best`); default is best-fit.
  * Magic number + used flag detect **invalid pointers** and **double free**.
  * Every block records its **owner pid**: when a process terminates, `mem_free_all_for_pid()`
    reclaims all of its memory, so leaks cannot outlive a process.
* **Stack pool (1 MB)** - 4 KB-page allocator. `stack_alloc` / `stack_free`. Each stack has an
  unused **guard page** below it and a **canary** word; the scheduler checks the canary on every
  context switch and kills a process that overflowed.
* Diagnostics: `mem_get_stats` (used/free/largest block/fragmentation), `mem_dump_heap`, `mem_heap_check`.

### Process manager (`process.c`)
* Process table of 16 PCBs (pid = slot index; pid 0 = null process).
* **States:** `CURRENT`, `READY`, `TERMINATED` (required) + `BLOCKED` (waiting for IPC), `SLEEPING` (extra).

```
 create ──> READY ──dispatch──> CURRENT ──quantum/preempt──> READY
                ^                  │  ├── ipc_receive (empty) ──> BLOCKED ──ipc_send──> READY
                │                  │  └── process_sleep ───────> SLEEPING ──timeout───> READY
                │                  └── exit / kill / fault ────> TERMINATED ──reaped (stack+heap freed)
```
* `process_create`, `process_exit`, `process_kill`, `process_reap`, `process_sleep`.
* Utility functions: `process_getpid/getppid`, `process_get`, `process_get_state`, `process_get_name`,
  `process_get/set_priority`, `process_find_by_name`, `process_count_state`, `process_list` (`ps`).
* **IPC:** per-process 8-slot mailbox; `ipc_send` (non-blocking) and `ipc_receive` (blocks the caller
  in state `BLOCKED` until a message arrives).

### Scheduler (`scheduler.c`)
* **Policy:** preemptive **priority scheduling with round-robin among equal priorities**
  (0 = highest, 7 = lowest). A pure round-robin mode is also available (`policy rr`).
* **Context switch:** `switch.S` saves/restores `edi esi ebx ebp eflags` and swaps `esp`.
  New processes get a hand-built initial stack frame that "returns" into `proc_start()`.
  Preemption is driven by the PIT timer interrupt (IRQ0).
* **Configurable time quantum:** `quantum N` (in 10 ms ticks, default 5).
* **Aging:** a READY process that waits `aging_interval` ticks gets its effective priority improved by 1
  (until it has had one slice), preventing starvation. `aging on|off|<interval>`.
* Ready-queue order uses per-process stamps: expired quantum / yield -> back of the line;
  preempted by higher priority -> keeps its place and remaining quantum.
* **Null process:** `kmain` itself; runs only when nothing else is READY and just executes `hlt`.

## Shell commands

```
ps                       process table (state, effective/base priority, CPU/wait ticks, stack, heap)
spawn <letter> <p> <n>   worker that prints <letter> once per tick of CPU, n ticks, priority p
kill <pid> | prio <pid> <p> | wait | uptime
quantum [n] | policy [rr|prio] | aging [on|off|<interval>]
mem | heap | malloc <bytes> | free <slot> | fit [first|best] | memtest | leak
demo rr | demo prio | demo aging | ipc | crash | overflow
```

## Demo script (for the video / viva)

```
ps                      # null + shell
memtest                 # heap alloc/free/coalesce/double-free, stack alloc/free
leak ; mem              # process allocates 10 blocks and exits; kernel reclaims them
demo rr                 # AAAABBBBCCCC... round-robin with quantum 5
quantum 2 ; demo rr     # AABBCC... - configurable quantum
demo prio               # C(prio 0) first, then B(3), then A(6)
aging off ; demo aging  # low-priority L starves until the hogs finish
aging on  ; demo aging  # L gets slices after ~100 ticks thanks to aging
ipc ; ps                # consumer BLOCKED, producer SLEEPING, messages exchanged
crash ; overflow        # divide-by-zero and stack overflow are contained, OS keeps running
```

## Checklist coverage
See `docs/Checklist.pdf` for the item-by-item mapping to code, and `docs/Project_Report.pdf`
for design details and test results.
