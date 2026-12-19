/**
 * @file threadpool_internal.h
 * @brief Private task and Chase-Lev work-stealing deque definitions
 */

#ifndef COBALT_MODULE_THREADPOOL_INTERNAL_H
#define COBALT_MODULE_THREADPOOL_INTERNAL_H

#include "cobalt/memory/allocator.h"
#include "cobalt/module/threadpool.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    cobalt_task_fn_t fn;
    void            *arg;
} cobalt_task_t;

/* Buffer slot for the Chase-Lev deque. Fields are atomic: a stealer whose top
 * sample went stale may speculatively read a slot the owner is recycling, and
 * that conflicting access must be well-defined even though the value is
 * discarded unless the subsequent top CAS succeeds (which proves that no slot
 * reuse could have raced with the read). */
typedef struct {
    _Atomic(cobalt_task_fn_t) fn;
    _Atomic(void *)           arg;
} chase_lev_slot_t;

typedef struct {
    chase_lev_slot_t *buffer;
    size_t            capacity;
    size_t            mask;
    _Alignas(64) atomic_size_t top;
    _Alignas(64) atomic_size_t bottom;
} chase_lev_deque_t;

static int chase_lev_init(chase_lev_deque_t *q, size_t capacity, cobalt_allocator_t *alloc)
{
    if (capacity < 2) {
        capacity = 2;
    }
    /* Round up to nearest power of 2 */
    size_t cap = 1;
    while (cap < capacity) {
        cap <<= 1;
    }

    q->capacity = cap;
    q->mask     = cap - 1;
    atomic_init(&q->top, 0);
    atomic_init(&q->bottom, 0);

    size_t buf_bytes = cap * sizeof(chase_lev_slot_t);
    q->buffer        = alloc ? (chase_lev_slot_t *)alloc->alloc(alloc, buf_bytes)
                             : (chase_lev_slot_t *)malloc(buf_bytes);
    return q->buffer ? 0 : -1;
}

static inline void chase_lev_destroy(chase_lev_deque_t *q, cobalt_allocator_t *alloc)
{
    if (q->buffer) {
        if (alloc) {
            alloc->free(alloc, q->buffer);
        } else {
            free(q->buffer);
        }
        q->buffer = NULL;
    }
}

static inline int chase_lev_push(chase_lev_deque_t *q, cobalt_task_t task)
{
    size_t b = atomic_load_explicit(&q->bottom, memory_order_relaxed);
    size_t t = atomic_load_explicit(&q->top, memory_order_acquire);
    if (b - t >= q->capacity) {
        return -1; /* Deque is full */
    }
    chase_lev_slot_t *slot = &q->buffer[b & q->mask];
    atomic_store_explicit(&slot->fn, task.fn, memory_order_relaxed);
    atomic_store_explicit(&slot->arg, task.arg, memory_order_relaxed);
    atomic_store_explicit(&q->bottom, b + 1, memory_order_release);
    return 0;
}

static inline int chase_lev_pop(chase_lev_deque_t *q, cobalt_task_t *out_task)
{
    size_t b = atomic_load_explicit(&q->bottom, memory_order_relaxed);
    if (b == 0) {
        return -1;
    }
    b--;
    atomic_store_explicit(&q->bottom, b, memory_order_relaxed);
    atomic_thread_fence(memory_order_seq_cst);

    size_t t = atomic_load_explicit(&q->top, memory_order_relaxed);
    if (t <= b) {
        chase_lev_slot_t *slot = &q->buffer[b & q->mask];
        out_task->fn           = atomic_load_explicit(&slot->fn, memory_order_relaxed);
        out_task->arg          = atomic_load_explicit(&slot->arg, memory_order_relaxed);
        if (t == b) {
            /* Last remaining element: compete with potential concurrent stealers */
            size_t expected_t = t;
            if (!atomic_compare_exchange_strong_explicit(
                    &q->top, &expected_t, t + 1, memory_order_seq_cst, memory_order_relaxed)) {
                /* Stealer won the race */
                atomic_store_explicit(&q->bottom, b + 1, memory_order_relaxed);
                return -1;
            }
            atomic_store_explicit(&q->bottom, b + 1, memory_order_relaxed);
        }
        return 0;
    } else {
        /* Deque was empty */
        atomic_store_explicit(&q->bottom, t, memory_order_relaxed);
        return -1;
    }
}

static inline int chase_lev_steal(chase_lev_deque_t *q, cobalt_task_t *out_task)
{
    size_t t = atomic_load_explicit(&q->top, memory_order_acquire);
    atomic_thread_fence(memory_order_seq_cst);
    size_t b = atomic_load_explicit(&q->bottom, memory_order_acquire);

    if (t < b) {
        chase_lev_slot_t *slot = &q->buffer[t & q->mask];
        out_task->fn           = atomic_load_explicit(&slot->fn, memory_order_relaxed);
        out_task->arg          = atomic_load_explicit(&slot->arg, memory_order_relaxed);
        if (atomic_compare_exchange_weak_explicit(
                &q->top, &t, t + 1, memory_order_seq_cst, memory_order_relaxed)) {
            return 0;
        }
    }
    return -1;
}

static inline size_t chase_lev_size(const chase_lev_deque_t *q)
{
    size_t b = atomic_load_explicit(&q->bottom, memory_order_relaxed);
    size_t t = atomic_load_explicit(&q->top, memory_order_relaxed);
    return (b >= t) ? (b - t) : 0;
}

#endif /* COBALT_MODULE_THREADPOOL_INTERNAL_H */
