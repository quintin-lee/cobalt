/**
 * @file checking_allocator.c
 * @brief Implementation of the hardened debug allocator
 */
#include "cobalt/memory/checking_allocator.h"

#include "cobalt/platform/thread.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define CHECKING_MAGIC 0x434F425F43484B31ULL /* "COB_CHK1" */
#define CHECKING_CANARY 0xA5A5A5A5A5A5A5A5ULL
#define CHECKING_FILL_NEW 0xCD
#define CHECKING_FILL_FREE 0xDD
#define DEAD_RING_SIZE 64

#define TO_CHECKING(self) ((cobalt_checking_allocator_t *)(self))

typedef struct checking_block {
    uint64_t               magic;
    size_t                 size;
    uint64_t               seq;
    uint64_t               canary_head;
    struct checking_block *prev;
    struct checking_block *next;
} checking_block_t;

struct cobalt_checking_allocator {
    cobalt_allocator_t                           base;
    cobalt_mutex_t                              *lock;
    checking_block_t                            *head;
    _Atomic size_t                               live;
    _Atomic size_t                               seq;
    _Atomic size_t                               violations;
    _Atomic(cobalt_checking_violation_handler_t) handler;
    _Atomic(void *)                              user_data;
    void                                        *dead_ring[DEAD_RING_SIZE];
    size_t                                       dead_next;
};

static const char *violation_name(cobalt_checking_violation_t violation)
{
    switch (violation) {
    case COBALT_CHECKING_DOUBLE_FREE:
        return "double free";
    case COBALT_CHECKING_FOREIGN_POINTER:
        return "foreign pointer";
    case COBALT_CHECKING_BAD_CANARY:
        return "corrupted canary";
    case COBALT_CHECKING_BAD_MAGIC:
        return "corrupted header";
    case COBALT_CHECKING_LEAK:
        return "leak";
    default:
        return "unknown violation";
    }
}

static void
default_violation_handler(cobalt_checking_violation_t violation, const char *msg, void *user_data)
{
    (void)user_data;
    fprintf(stderr, "[cobalt-checking] %s: %s\n", violation_name(violation), msg);
    /* Leaks are diagnostic; corruption means the process state is untrustworthy. */
    if (violation != COBALT_CHECKING_LEAK) {
        abort();
    }
}

static void report_violation(cobalt_checking_allocator_t *alloc,
                             cobalt_checking_violation_t  violation,
                             const char                  *msg)
{
    atomic_fetch_add_explicit(&alloc->violations, 1, memory_order_relaxed);
    cobalt_checking_violation_handler_t handler =
        atomic_load_explicit(&alloc->handler, memory_order_acquire);
    if (handler) {
        void *user_data = atomic_load_explicit(&alloc->user_data, memory_order_acquire);
        handler(violation, msg, user_data);
    } else {
        default_violation_handler(violation, msg, NULL);
    }
}

static void *checking_alloc_impl(cobalt_checking_allocator_t *alloc, size_t size)
{
    if (size > SIZE_MAX - sizeof(checking_block_t) - sizeof(uint64_t)) {
        return NULL;
    }

    cobalt_mutex_lock(alloc->lock);
    checking_block_t *block =
        (checking_block_t *)malloc(sizeof(checking_block_t) + size + sizeof(uint64_t));
    if (!block) {
        cobalt_mutex_unlock(alloc->lock);
        return NULL;
    }

    block->magic       = CHECKING_MAGIC;
    block->size        = size;
    block->seq         = atomic_fetch_add_explicit(&alloc->seq, 1, memory_order_relaxed) + 1;
    block->canary_head = CHECKING_CANARY;

    unsigned char *user = (unsigned char *)block + sizeof(checking_block_t);
    memset(user, CHECKING_FILL_NEW, size);
    memcpy(user + size, &(uint64_t){CHECKING_CANARY}, sizeof(uint64_t));

    block->prev = NULL;
    block->next = alloc->head;
    if (block->next) {
        block->next->prev = block;
    }
    alloc->head = block;
    atomic_fetch_add_explicit(&alloc->live, 1, memory_order_relaxed);
    cobalt_mutex_unlock(alloc->lock);

    return user;
}

static checking_block_t *find_block(cobalt_checking_allocator_t *alloc, void *ptr)
{
    checking_block_t *block = (checking_block_t *)((unsigned char *)ptr - sizeof(checking_block_t));
    for (checking_block_t *cur = alloc->head; cur; cur = cur->next) {
        if (cur == block) {
            return cur;
        }
    }
    return NULL;
}

static void checking_free_impl(cobalt_checking_allocator_t *alloc, void *ptr)
{
    if (!ptr) {
        return;
    }

    cobalt_mutex_lock(alloc->lock);
    checking_block_t *block = find_block(alloc, ptr);
    if (!block) {
        int double_free = 0;
        for (size_t i = 0; i < DEAD_RING_SIZE; i++) {
            if (alloc->dead_ring[i] == ptr) {
                double_free = 1;
                break;
            }
        }
        cobalt_mutex_unlock(alloc->lock);
        /* Never pass an unregistered pointer to free(): that is itself UB. */
        report_violation(alloc,
                         double_free ? COBALT_CHECKING_DOUBLE_FREE
                                     : COBALT_CHECKING_FOREIGN_POINTER,
                         double_free ? "pointer freed twice" : "free of unregistered pointer");
        return;
    }

    if (block->prev) {
        block->prev->next = block->next;
    } else {
        alloc->head = block->next;
    }
    if (block->next) {
        block->next->prev = block->prev;
    }
    atomic_fetch_sub_explicit(&alloc->live, 1, memory_order_relaxed);
    alloc->dead_ring[alloc->dead_next] = ptr;
    alloc->dead_next                   = (alloc->dead_next + 1) % DEAD_RING_SIZE;

    int    magic_ok  = block->magic == CHECKING_MAGIC;
    size_t usable    = magic_ok ? block->size : 0;
    int    canary_ok = 0;
    if (magic_ok) {
        uint64_t tail = 0;
        memcpy(&tail, (unsigned char *)ptr + usable, sizeof(tail));
        canary_ok = block->canary_head == CHECKING_CANARY && tail == CHECKING_CANARY;
    }
    cobalt_mutex_unlock(alloc->lock);

    if (!magic_ok) {
        report_violation(alloc, COBALT_CHECKING_BAD_MAGIC, "allocation header was overwritten");
    } else if (!canary_ok) {
        report_violation(alloc, COBALT_CHECKING_BAD_CANARY, "guard bytes were modified");
    }

    if (usable) {
        memset(ptr, CHECKING_FILL_FREE, usable);
    }
    free(block);
}

static void *checking_realloc_impl(cobalt_checking_allocator_t *alloc, void *ptr, size_t new_size)
{
    if (!ptr) {
        return checking_alloc_impl(alloc, new_size);
    }
    if (new_size == 0) {
        checking_free_impl(alloc, ptr);
        return NULL;
    }

    cobalt_mutex_lock(alloc->lock);
    checking_block_t *old      = find_block(alloc, ptr);
    size_t            old_size = old && old->magic == CHECKING_MAGIC ? old->size : 0;
    cobalt_mutex_unlock(alloc->lock);

    void *fresh = checking_alloc_impl(alloc, new_size);
    if (!fresh) {
        return NULL;
    }
    if (old_size) {
        memcpy(fresh, ptr, old_size < new_size ? old_size : new_size);
    }
    checking_free_impl(alloc, ptr);
    return fresh;
}

static void *vtable_alloc(cobalt_allocator_t *self, size_t size)
{
    return checking_alloc_impl(TO_CHECKING(self), size);
}

static void vtable_free(cobalt_allocator_t *self, void *ptr)
{
    checking_free_impl(TO_CHECKING(self), ptr);
}

static void *vtable_realloc(cobalt_allocator_t *self, void *ptr, size_t new_size)
{
    return checking_realloc_impl(TO_CHECKING(self), ptr, new_size);
}

cobalt_checking_allocator_t *cobalt_checking_allocator_create(void)
{
    cobalt_checking_allocator_t *alloc =
        (cobalt_checking_allocator_t *)calloc(1, sizeof(cobalt_checking_allocator_t));
    if (!alloc) {
        return NULL;
    }

    alloc->lock = cobalt_mutex_create();
    if (!alloc->lock) {
        free(alloc);
        return NULL;
    }

    alloc->base.alloc   = vtable_alloc;
    alloc->base.free    = vtable_free;
    alloc->base.realloc = vtable_realloc;
    atomic_init(&alloc->live, 0);
    atomic_init(&alloc->seq, 0);
    atomic_init(&alloc->violations, 0);
    atomic_init(&alloc->handler, NULL);
    atomic_init(&alloc->user_data, NULL);
    return alloc;
}

void cobalt_checking_allocator_destroy(cobalt_checking_allocator_t *alloc)
{
    if (!alloc) {
        return;
    }

    cobalt_mutex_lock(alloc->lock);
    checking_block_t *leaked = alloc->head;
    alloc->head              = NULL;
    atomic_store_explicit(&alloc->live, 0, memory_order_relaxed);
    cobalt_mutex_unlock(alloc->lock);

    while (leaked) {
        checking_block_t *next = leaked->next;
        char              msg[128];
        snprintf(msg,
                 sizeof(msg),
                 "block seq=%llu size=%zu at user+%p",
                 (unsigned long long)leaked->seq,
                 leaked->size,
                 (void *)((unsigned char *)leaked + sizeof(checking_block_t)));
        report_violation(alloc, COBALT_CHECKING_LEAK, msg);
        free(leaked);
        leaked = next;
    }

    /* cobalt_mutex_destroy frees the mutex object itself. */
    cobalt_mutex_destroy(alloc->lock);
    free(alloc);
}

cobalt_allocator_t *cobalt_checking_allocator_base(cobalt_checking_allocator_t *alloc)
{
    return alloc ? &alloc->base : NULL;
}

void cobalt_checking_allocator_set_violation_handler(cobalt_checking_allocator_t        *alloc,
                                                     cobalt_checking_violation_handler_t handler,
                                                     void                               *user_data)
{
    if (!alloc) {
        return;
    }
    atomic_store_explicit(&alloc->user_data, user_data, memory_order_release);
    atomic_store_explicit(&alloc->handler, handler, memory_order_release);
}

size_t cobalt_checking_allocator_live_blocks(const cobalt_checking_allocator_t *alloc)
{
    return alloc ? atomic_load_explicit(&alloc->live, memory_order_relaxed) : 0;
}

size_t cobalt_checking_allocator_violation_count(const cobalt_checking_allocator_t *alloc)
{
    return alloc ? atomic_load_explicit(&alloc->violations, memory_order_relaxed) : 0;
}

size_t cobalt_checking_allocator_report(const cobalt_checking_allocator_t *alloc, FILE *out)
{
    if (!alloc) {
        return 0;
    }
    FILE  *stream = out ? out : stderr;
    size_t count  = 0;
    cobalt_mutex_lock(alloc->lock);
    for (checking_block_t *cur = alloc->head; cur; cur = cur->next) {
        fprintf(stream, "block seq=%llu size=%zu\n", (unsigned long long)cur->seq, cur->size);
        count++;
    }
    cobalt_mutex_unlock(alloc->lock);
    return count;
}
