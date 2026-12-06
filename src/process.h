/* process.h - kacchiOS process manager */
#ifndef PROCESS_H
#define PROCESS_H

#include "types.h"

#define MAX_PROCS       16
#define PROC_NAME_LEN   16
#define PRIO_HIGHEST    0          /* lower number = more important */
#define PRIO_LOWEST     7
#define PRIO_DEFAULT    4
#define PRIO_NULL       255        /* the null (idle) process */
#define DEFAULT_STACK   8192
#define STACK_CANARY    0xDEADC0DEu
#define MBOX_SIZE       8

/* The three mandatory states are CURRENT, READY, TERMINATED.
 * BLOCKED (waiting for an IPC message) and SLEEPING are the extra states. */
typedef enum {
    PROC_UNUSED = 0,
    PROC_CURRENT,
    PROC_READY,
    PROC_TERMINATED,
    PROC_BLOCKED,
    PROC_SLEEPING
} proc_state_t;

typedef struct {
    int  sender;
    int  value;
    char text[16];
} message_t;

typedef struct pcb {
    int          pid;
    char         name[PROC_NAME_LEN];
    proc_state_t state;

    int          prio;            /* base priority                     */
    int          eff_prio;        /* effective priority (after aging)  */

    uint32_t     esp;             /* saved stack pointer (context)     */
    void*        stack_base;      /* lowest address; NULL for null proc */
    uint32_t     stack_size;
    void       (*entry)(void*);
    void*        arg;

    int          parent;
    int          exit_code;
    int          reaped;          /* resources already released?       */

    uint32_t     quantum_left;    /* ticks left in current time slice  */
    uint32_t     wait_ticks;      /* ticks spent READY since last run (aging) */
    uint32_t     cpu_ticks;       /* total CPU ticks consumed          */
    uint32_t     wait_total;      /* total ticks spent READY           */
    uint32_t     dispatches;      /* times scheduled onto the CPU      */
    uint32_t     created_at;
    uint32_t     wake_tick;       /* for SLEEPING                      */
    uint32_t     queue_seq;       /* ready-queue position stamp (lower = earlier in line) */

    message_t    mbox[MBOX_SIZE]; /* IPC mailbox (ring buffer)         */
    int          mb_head, mb_count;
} pcb_t;

extern pcb_t  proc_table[MAX_PROCS];
extern pcb_t* current_proc;

/* ---- lifecycle ---- */
void process_init(void);
int  process_create(const char* name, void (*entry)(void*), void* arg, int prio, uint32_t stack_size);
void process_exit(int code) __attribute__((noreturn));
int  process_kill(int pid);                 /* 0 ok, -1 no such pid, -2 not allowed */
void process_reap(void);                    /* release resources of TERMINATED processes */
void process_sleep(uint32_t ticks);

/* ---- queries / utility functions ---- */
int          process_getpid(void);
int          process_getppid(void);
pcb_t*       process_get(int pid);
proc_state_t process_get_state(int pid);
const char*  process_get_name(int pid);
int          process_get_priority(int pid);
int          process_set_priority(int pid, int prio);
int          process_find_by_name(const char* name);
int          process_count_state(proc_state_t st);
const char*  process_state_name(proc_state_t st);
void         process_list(void);            /* "ps" */

/* ---- IPC (message passing) ---- */
int ipc_send(int pid, int value, const char* text);   /* 0 ok, -1 bad pid, -2 mailbox full */
int ipc_receive(message_t* out);                      /* blocks until a message arrives */
int ipc_try_receive(message_t* out);                  /* 0 got one, -1 empty */

#endif
