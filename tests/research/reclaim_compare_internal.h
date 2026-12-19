/**
 * @file reclaim_compare_internal.h
 * @brief Shared types and backend hooks for the safe-reclamation comparison harness
 */

#ifndef COBALT_TESTS_RESEARCH_RECLAIM_COMPARE_INTERNAL_H
#define COBALT_TESTS_RESEARCH_RECLAIM_COMPARE_INTERNAL_H

#include "cobalt/memory/ebr.h"
#include "cobalt/platform/thread.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define N_TABLE 4096u
#define N_KEYS 8192u
#define N_POOL 65536u
#define TOTAL_OPS 262144u
#define MAX_THREADS 16
#define HP_SLOTS 32
#define LONG_EVERY 1000u
#define BATCH_CAP 64u
#define RECLAIM_EVERY 128u
#define SEED_BASE 0x12345678u

/* ------------------------------------------------------------------ */
/* primitives                                                          */
/* ------------------------------------------------------------------ */

typedef struct node {
    uint32_t     key;
    uint32_t     value;
    struct node *defer_next; /* used while in a deferred list */
} node_t;

/* C11 has no _Atomic pointer type; store node pointers as uintptr atomics
 * (the codebase convention, cf. lfhashmap.c _Atomic(uintptr_t)). */
typedef atomic_uintptr_t atomic_node_t;

/* boundary casts between node pointers and their atomic storage form */
#define ANODE(v) ((atomic_node_t)(uintptr_t)(v))
#define NNODE(a) ((node_t *)(uintptr_t)(a))

typedef struct {
    atomic_node_t free_head;
    atomic_uint   in_free;
    atomic_uint   stalls;
} pool_t;

typedef struct {
    atomic_node_t slots[N_TABLE];
} table_t;

typedef struct {
    uint32_t state;
} rng_t;

typedef int (*reclaim_hook_fn)(void *ctx);

/* forward: pool_alloc's backpressure hook */
node_t *pool_alloc(pool_t *p, void *reclaim_ctx, reclaim_hook_fn do_reclaim);

static inline void pool_return_node(pool_t *p, node_t *n)
{
    atomic_node_t old = atomic_load_explicit(&p->free_head, memory_order_relaxed);
    n->defer_next     = NNODE(old);
    while (atomic_compare_exchange_weak_explicit(
        &p->free_head, &old, ANODE(n), memory_order_release, memory_order_relaxed)) {
    }
    atomic_fetch_add_explicit(&p->in_free, 1, memory_order_relaxed);
}

typedef struct {
    const char *name;
    void       *state;

    void (*thread_init)(void *state, int bidx);
    void (*thread_fini)(void *state, int bidx);
    void (*op_enter)(void *state, int bidx);            /* open per-op protection  */
    void (*op_exit)(void *state, int bidx);             /* close it               */
    void (*pin_node)(void *state, int bidx, node_t *n); /* hazard publish (HP) */
    void (*unpin_node)(void *state, int bidx, node_t *n);
    void (*retire)(void *state, int bidx, node_t *n, pool_t *pool);
    int (*reclaim)(void *state, int bidx, pool_t *pool);
    void (*batch_begin)(void *state, int bidx, unsigned count, pool_t *pool);
    void (*batch_end)(void *state, int bidx, unsigned count, pool_t *pool);
    void (*finalize)(void *state, pool_t *pool);
} rc_backend_t;

typedef struct {
    int bidx;
} rc_thread_t;

/* ---------------- EBR ---------------- */

typedef struct {
    cobalt_ebr_t        *ebr;
    cobalt_ebr_handle_t *handles[2 * MAX_THREADS]; /* [2*i] ops, [2*i+1] batch */
} ebr_state_t;

typedef struct {
    atomic_node_t slots[MAX_THREADS][HP_SLOTS];
    unsigned      cursor[MAX_THREADS];
    atomic_node_t defer_head[MAX_THREADS]; /* per-thread deferred LIFO   */
    atomic_uint   fb_readers;              /* batch overflow reader cnt  */
} hp_state_t;

typedef struct {
    atomic_uint   readers;
    atomic_node_t defer_head; /* global LIFO */
} rcu_state_t;

void rc_install_ebr(rc_backend_t *b, ebr_state_t *es);
void rc_install_hp(rc_backend_t *b, hp_state_t *hs);
void rc_install_rcu(rc_backend_t *b, rcu_state_t *rs);

#endif /* COBALT_TESTS_RESEARCH_RECLAIM_COMPARE_INTERNAL_H */
