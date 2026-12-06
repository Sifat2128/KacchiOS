/* memory.c - kacchiOS memory manager: heap + stack pool
 *
 * HEAP
 *   One contiguous region carved into blocks. Every block starts with a
 *   16-byte header. Blocks are linked in *physical* order: next block =
 *   this + header + size, and each header remembers the physical previous
 *   block. That makes coalescing on free() O(1).
 *
 *   Optimisations over a naive allocator:
 *     - block splitting (no whole-block waste on small requests)
 *     - immediate coalescing with both neighbours on free
 *     - selectable first-fit / best-fit search
 *     - 16-byte alignment, magic number + used flag => detects invalid
 *       pointers and double frees
 *     - every block records its owner pid, so ALL memory of a process is
 *       reclaimed when it terminates (no leaks survive a process)
 *
 * STACK POOL
 *   Page (4 KB) granular first-fit allocator over a bitmap-like owner table.
 *   Each stack gets a canary word at its lowest address (checked by the
 *   scheduler) to detect stack overflow.
 */
#include "memory.h"
#include "process.h"
#include "interrupt.h"
#include "kprintf.h"
#include "string.h"

extern char __kernel_end[];

#define BLK_MAGIC   0xB10CCAFEu
#define ALIGN       16u
#define ALIGN_UP(x) (((x) + (ALIGN - 1u)) & ~(ALIGN - 1u))

typedef struct blk {
    uint32_t    magic;
    uint32_t    size;     /* payload bytes (multiple of 16) */
    struct blk* prev;     /* physically previous block, or NULL */
    int16_t     owner;    /* pid that allocated it */
    uint16_t    used;     /* 1 = allocated, 0 = free */
} blk_t;                  /* sizeof == 16 */

#define HDR sizeof(blk_t)

static uint8_t*     heap_start;
static uint8_t*     heap_end;
static uint8_t*     stack_pool;
static fit_policy_t fit_policy = FIT_BEST;

/* stack pool bookkeeping, one entry per 4 KB page */
static int16_t  pg_owner[STACK_PAGES];   /* -1 = free */
static uint16_t pg_run[STACK_PAGES];     /* >0 only on first page of a run: run length */

static inline blk_t* next_blk(blk_t* b) {
    blk_t* n = (blk_t*)((uint8_t*)b + HDR + b->size);
    return (uint8_t*)n < heap_end ? n : NULL;
}

void mem_init(void) {
    heap_start = (uint8_t*)ALIGN_UP((uint32_t)__kernel_end);
    heap_end   = heap_start + HEAP_SIZE;
    stack_pool = heap_end;

    blk_t* first = (blk_t*)heap_start;
    first->magic = BLK_MAGIC;
    first->size  = HEAP_SIZE - HDR;
    first->prev  = NULL;
    first->owner = -1;
    first->used  = 0;

    for (uint32_t i = 0; i < STACK_PAGES; i++) { pg_owner[i] = -1; pg_run[i] = 0; }
}

void mem_set_policy(fit_policy_t p) { fit_policy = p; }
fit_policy_t mem_get_policy(void)   { return fit_policy; }

/* ------------------------------------------------------------------ heap */

void* kmalloc(size_t size) {
    if (size == 0 || size > HEAP_SIZE) return NULL;
    size = ALIGN_UP(size);

    uint32_t flags = irq_save();

    blk_t* best = NULL;
    for (blk_t* b = (blk_t*)heap_start; b; b = next_blk(b)) {
        if (b->used || b->size < size) continue;
        if (fit_policy == FIT_FIRST) { best = b; break; }
        if (!best || b->size < best->size) best = b;
        if (b->size == size) break;                 /* perfect fit */
    }
    if (!best) { irq_restore(flags); return NULL; }

    /* split if the remainder can hold a header plus at least 16 bytes */
    if (best->size >= size + HDR + ALIGN) {
        blk_t* rest = (blk_t*)((uint8_t*)best + HDR + size);
        rest->magic = BLK_MAGIC;
        rest->size  = best->size - size - HDR;
        rest->prev  = best;
        rest->owner = -1;
        rest->used  = 0;
        blk_t* after = next_blk(rest);
        if (after) after->prev = rest;
        best->size = size;
    }
    best->used  = 1;
    best->owner = (int16_t)process_getpid();

    irq_restore(flags);
    return (void*)(best + 1);
}

void* kcalloc(size_t size) {
    void* p = kmalloc(size);
    if (p) memset(p, 0, size);
    return p;
}

/* merge b with its free neighbours; returns the surviving block */
static blk_t* coalesce(blk_t* b) {
    blk_t* n = next_blk(b);
    if (n && !n->used) {                      /* absorb next */
        b->size += HDR + n->size;
        blk_t* nn = next_blk(b);
        if (nn) nn->prev = b;
    }
    if (b->prev && !b->prev->used) {          /* get absorbed by prev */
        blk_t* p = b->prev;
        p->size += HDR + b->size;
        blk_t* nn = next_blk(p);
        if (nn) nn->prev = p;
        b = p;
    }
    return b;
}

int kfree(void* ptr) {
    if (!ptr) return -1;
    uint8_t* p = (uint8_t*)ptr;
    if (p < heap_start + HDR || p >= heap_end || ((uint32_t)p & (ALIGN - 1u))) return -1;

    uint32_t flags = irq_save();
    blk_t* b = (blk_t*)p - 1;
    if (b->magic != BLK_MAGIC) { irq_restore(flags); return -1; }
    if (!b->used)              { irq_restore(flags); return -2; }   /* double free */

    b->used  = 0;
    b->owner = -1;
    coalesce(b);
    irq_restore(flags);
    return 0;
}

int mem_free_all_for_pid(int pid) {
    int count = 0;
    uint32_t flags = irq_save();

    for (blk_t* b = (blk_t*)heap_start; b; b = next_blk(b))
        if (b->used && b->owner == pid) { b->used = 0; b->owner = -1; count++; }

    /* single sweep to merge adjacent free blocks */
    for (blk_t* b = (blk_t*)heap_start; b; b = next_blk(b)) {
        if (b->used) continue;
        blk_t* n;
        while ((n = next_blk(b)) != NULL && !n->used) {
            b->size += HDR + n->size;
            blk_t* nn = next_blk(b);
            if (nn) nn->prev = b;
        }
    }
    irq_restore(flags);
    return count;
}

uint32_t mem_pid_heap_bytes(int pid) {
    uint32_t total = 0;
    uint32_t flags = irq_save();
    for (blk_t* b = (blk_t*)heap_start; b; b = next_blk(b))
        if (b->used && b->owner == pid) total += b->size;
    irq_restore(flags);
    return total;
}

/* ----------------------------------------------------------- stack pool */

void* stack_alloc(size_t size, int pid) {
    if (size == 0) return NULL;
    uint32_t pages = (size + STACK_PAGE_SIZE - 1) / STACK_PAGE_SIZE;
    uint32_t need  = pages + 1;                 /* +1 guard page below the stack */
    if (need > STACK_PAGES) return NULL;

    uint32_t flags = irq_save();
    uint32_t run = 0, start = 0;
    for (uint32_t i = 0; i < STACK_PAGES; i++) {
        if (pg_owner[i] == -1) {
            if (run == 0) start = i;
            if (++run == need) {
                for (uint32_t j = start; j < start + need; j++) pg_owner[j] = (int16_t)pid;
                pg_run[start] = (uint16_t)need;
                irq_restore(flags);
                /* page 'start' is the guard; the usable stack begins one page above it */
                void* base = stack_pool + (start + 1) * STACK_PAGE_SIZE;
                memset(base, 0, pages * STACK_PAGE_SIZE);
                return base;
            }
        } else {
            run = 0;
        }
    }
    irq_restore(flags);
    return NULL;
}

/* base -> index of the run's first page (the guard page) */
static int stack_index(void* base) {
    uint8_t* p = (uint8_t*)base;
    if (p < stack_pool + STACK_PAGE_SIZE || p >= stack_pool + STACK_POOL_SIZE) return -1;
    if ((uint32_t)(p - stack_pool) % STACK_PAGE_SIZE) return -1;
    int idx = (int)((uint32_t)(p - stack_pool) / STACK_PAGE_SIZE) - 1;
    return pg_run[idx] ? idx : -1;
}

int stack_free(void* base) {
    uint32_t flags = irq_save();
    int idx = stack_index(base);
    if (idx < 0) { irq_restore(flags); return -1; }
    uint32_t n = pg_run[idx];
    for (uint32_t j = 0; j < n; j++) pg_owner[idx + j] = -1;
    pg_run[idx] = 0;
    irq_restore(flags);
    return 0;
}

int stack_free_for_pid(int pid) {
    int freed = 0;
    uint32_t flags = irq_save();
    for (uint32_t i = 0; i < STACK_PAGES; i++) {
        if (pg_run[i] && pg_owner[i] == pid) {
            uint32_t n = pg_run[i];
            for (uint32_t j = 0; j < n; j++) pg_owner[i + j] = -1;
            pg_run[i] = 0;
            freed++;
        }
    }
    irq_restore(flags);
    return freed;
}

size_t stack_size_of(void* base) {
    int idx = stack_index(base);
    return idx < 0 ? 0 : (size_t)(pg_run[idx] - 1) * STACK_PAGE_SIZE;   /* excludes guard page */
}

/* ------------------------------------------------------------ diagnostics */

void mem_get_stats(mem_stats_t* s) {
    memset(s, 0, sizeof(*s));
    uint32_t flags = irq_save();
    for (blk_t* b = (blk_t*)heap_start; b; b = next_blk(b)) {
        if (b->used) { s->used_blocks++; s->heap_used += b->size; }
        else {
            s->free_blocks++; s->heap_free += b->size;
            if (b->size > s->largest_free) s->largest_free = b->size;
        }
    }
    s->heap_total = HEAP_SIZE;
    s->frag_percent = s->heap_free ? 100u - (s->largest_free * 100u) / s->heap_free : 0;
    s->stack_pages_total = STACK_PAGES;
    for (uint32_t i = 0; i < STACK_PAGES; i++) if (pg_owner[i] != -1) s->stack_pages_used++;
    irq_restore(flags);
}

void mem_print_stats(void) {
    mem_stats_t s;
    mem_get_stats(&s);
    kprintf("Heap  : %u bytes total, %u used in %u blocks, %u free in %u blocks\n",
            s.heap_total, s.heap_used, s.used_blocks, s.heap_free, s.free_blocks);
    kprintf("        largest free block %u bytes, fragmentation ~%u%%, policy = %s\n",
            s.largest_free, s.frag_percent, fit_policy == FIT_BEST ? "best-fit" : "first-fit");
    kprintf("Stacks: %u of %u pages (4 KB each) in use\n",
            s.stack_pages_used, s.stack_pages_total);
    kprintf("Layout: heap %p - %p, stack pool %p - %p\n",
            heap_start, heap_end, stack_pool, stack_pool + STACK_POOL_SIZE);
}

void mem_dump_heap(void) {
    kprintf("  addr        size   owner  state\n");
    uint32_t flags = irq_save();
    for (blk_t* b = (blk_t*)heap_start; b; b = next_blk(b)) {
        kprintf("  %p  %-6u %-5d  %s\n", (uint8_t*)(b + 1), b->size,
                b->used ? b->owner : -1, b->used ? "USED" : "free");
    }
    irq_restore(flags);
}

int mem_heap_check(void) {
    uint32_t flags = irq_save();
    uint32_t total = 0;
    blk_t* prev = NULL;
    int rc = 0;
    for (blk_t* b = (blk_t*)heap_start; b; b = next_blk(b)) {
        if (b->magic != BLK_MAGIC || b->prev != prev) { rc = -1; break; }
        total += HDR + b->size;
        prev = b;
    }
    if (rc == 0 && total != HEAP_SIZE) rc = -1;
    irq_restore(flags);
    return rc;
}
