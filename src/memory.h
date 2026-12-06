/* memory.h - kacchiOS memory manager
 *
 * Physical layout (all above the kernel image, see link.ld):
 *
 *   __kernel_end -> +--------------------+
 *                   |   HEAP  (4 MB)     |  variable-size blocks, kmalloc/kfree
 *                   +--------------------+
 *                   |   STACK POOL (1MB) |  4 KB pages: [guard][stack...] per process
 *                   +--------------------+
 */
#ifndef MEMORY_H
#define MEMORY_H

#include "types.h"

#define HEAP_SIZE        (4u * 1024u * 1024u)
#define STACK_POOL_SIZE  (1u * 1024u * 1024u)
#define STACK_PAGE_SIZE  4096u
#define STACK_PAGES      (STACK_POOL_SIZE / STACK_PAGE_SIZE)

/* Heap block search policy (selectable at run time) */
typedef enum { FIT_FIRST = 0, FIT_BEST = 1 } fit_policy_t;

typedef struct {
    uint32_t heap_total;      /* usable bytes in heap (payload + headers)   */
    uint32_t heap_used;       /* bytes in allocated blocks (payload)        */
    uint32_t heap_free;       /* bytes in free blocks (payload)             */
    uint32_t largest_free;    /* biggest single free payload                */
    uint32_t used_blocks;
    uint32_t free_blocks;
    uint32_t frag_percent;    /* external fragmentation: 100*(1 - largest/free) */
    uint32_t stack_pages_total;
    uint32_t stack_pages_used;
} mem_stats_t;

void  mem_init(void);

/* ---- heap ---- */
void* kmalloc(size_t size);              /* owner = calling process; NULL on failure */
void* kcalloc(size_t size);              /* zero-filled kmalloc                       */
int   kfree(void* ptr);                  /* 0 ok, -1 invalid pointer, -2 double free  */
int   mem_free_all_for_pid(int pid);     /* free every heap block owned by pid; returns count */
void  mem_set_policy(fit_policy_t p);
fit_policy_t mem_get_policy(void);

/* ---- stack pool ---- */
void* stack_alloc(size_t size, int pid); /* returns LOWEST address of the stack; NULL on failure */
int   stack_free(void* base);            /* 0 ok, -1 invalid */
int   stack_free_for_pid(int pid);       /* returns number of runs freed */
size_t stack_size_of(void* base);        /* actual (page-rounded) size */

/* ---- diagnostics ---- */
void  mem_get_stats(mem_stats_t* out);
void  mem_print_stats(void);
void  mem_dump_heap(void);               /* list every heap block */
int   mem_heap_check(void);              /* 0 = heap structure consistent */
uint32_t mem_pid_heap_bytes(int pid);    /* bytes of heap held by pid */

#endif
