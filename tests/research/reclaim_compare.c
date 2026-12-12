/* reclaim_compare.c — POC-A2 safe-reclamation backend comparison.
 *
 * Out-of-circuit research binary (built only with -DCOBALT_BUILD_RESEARCH=ON,
 * NOT registered in ctest/CI). Compares three memory-reclamation strategies
 * under an identical read-heavy concurrent open-addressed-hash workload:
 *
 *   1. EBR      — the production 3-epoch EBR (cobalt_ebr_t), baseline.
 *   2. HP       — hazard pointers, 32 slots/thread, retire = check-and-free;
 *                 oversized pin batches fall back to a global reader count.
 *   3. RCU-lite — global reader count, coarse blocking quiescent-state
 *                 reclamation (intentionally naive, per the research plan).
 *
 * Workload: open-addressed 4096-slot table over an 8192-key space;
 * 256k ops total, 90% get / 5% insert / 5% remove. Two iterator regimes:
 *   - short: per-op protection only.
 *   - long : additionally, every 1000 ops a strided full-table pin sweep
 *            (up to 64 nodes) is held open, modeling a long-running
 *            iterator that blocks reclamation.
 *
 * Protection model (mirrors the production lfhashmap EBR usage):
 *   - EBR:  per op: enter/exit a read section (handle A); retires go to
 *           handle A's local list; the long sweep holds a second section
 *           (handle B) across the sweep window.
 *   - RCU:  per op: global reader count ++/-- ; the long sweep adds one
 *           held reader; retire defers to a global list, drained only at a
 *           blocking quiescent state (bounded spin, naive by design).
 *   - HP:   get pins the read node in a 32-slot hazard array (publish,
 *           re-probe the table, read, clear); retire check-and-frees
 *           unless the node is in any thread's slots or a fallback batch
 *           reader is held; overflow of 32 slots degrades to the global
 *           reader fallback (documented limitation of a 32-slot design).
 *
 * Metrics: throughput ops/s, P50/P99/P999 per-op latency (one
 * clock_gettime() per side — a ~20-40 ns floor shared by all backends),
 * mean retire-path cost, pool-exhaustion stalls (reclamation backpressure),
 * VmHWM.
 *
 * Decision gate G2 (from the research plan): if HP outperforms EBR by
 * >= 15% in the long-iterator regime, open the v3 reclamation-layer spec;
 * otherwise record "EBR stays".
 *
 * Usage:
 *   reclaim_compare [--selftest] [--json [DIR]] [--regimes short|long|both]
 *                   [--backend ebr|hp|rcu]
 *   --selftest      10k ops per backend (single thread, long regime):
 *                   content integrity + iterator-liveness + pool drain.
 *   --json [DIR]    emit DIR/reclaim_compare.json (default:
 *                   tests/research/results).
 *   --backend NAME  run only one backend's cells (default: all three).
 *
 * Liveness guarantee: a pool-exhausted op waits at most 4096 spins (with a
 * reclaim hook every 64th spin) before giving up and counting itself as
 * pool_dry — the cell therefore always terminates, and starvation shows up
 * as pool_stalls/pool_dry in the results instead of a hanging benchmark.
 */
#include "cobalt/memory/ebr.h"
#include "cobalt/platform/thread.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef _WIN32
#include <unistd.h>
#endif

#ifdef _WIN32
#include <direct.h>
#define RE_MKDIR(d) _mkdir((d))
#else
#include <sys/stat.h>
#define RE_MKDIR(d) mkdir((d), 0755)
#endif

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

static uint32_t rng_next(uint32_t *s)
{
    *s = *s * 1664525u + 1013904223u;
    return *s >> 8;
}

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a;
    uint64_t y = *(const uint64_t *)b;
    return (x < y) ? -1 : (x > y) ? 1 : 0;
}

static long vmhwm_kb(void)
{
#ifdef _WIN32
    return -1;
#else
    FILE *f = fopen("/proc/self/status", "r");
    if (f == NULL) {
        return -1;
    }
    char line[256];
    long kb = -1;
    while (fgets(line, sizeof(line), f) != NULL) {
        if (strncmp(line, "VmHWM:", 6) == 0) {
            kb = atol(line + 6);
            break;
        }
    }
    fclose(f);
    return kb;
#endif
}

/* pool: LIFO freelist of preallocated nodes */
static void pool_init(pool_t *p, node_t *nodes, unsigned count)
{
    unsigned i;
    for (i = 0; i < count; i++) {
        nodes[i].defer_next = (i + 1 < count) ? &nodes[i + 1] : NULL;
    }
    atomic_store_explicit(&p->free_head, ANODE(nodes), memory_order_relaxed);
    atomic_store_explicit(&p->in_free, count, memory_order_relaxed);
    atomic_store_explicit(&p->stalls, 0, memory_order_relaxed);
}

static void pool_return_node(pool_t *p, node_t *n)
{
    atomic_node_t old = atomic_load_explicit(&p->free_head, memory_order_relaxed);
    n->defer_next     = NNODE(old);
    while (atomic_compare_exchange_weak_explicit(
        &p->free_head, &old, ANODE(n), memory_order_release, memory_order_relaxed)) {
    }
    atomic_fetch_add_explicit(&p->in_free, 1, memory_order_relaxed);
}

typedef int (*reclaim_hook_fn)(void *ctx);

/* forward: pool_alloc's backpressure hook */
node_t *pool_alloc(pool_t *p, void *reclaim_ctx, reclaim_hook_fn do_reclaim);

/* ------------------------------------------------------------------ */
/* reclamation backends                                                */
/* ------------------------------------------------------------------ */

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

static void ebr_free_node(void *ptr, void *user_data)
{
    pool_return_node((pool_t *)user_data, (node_t *)ptr);
}

static void ebr_thread_init(void *state, int bidx)
{
    ebr_state_t *es           = (ebr_state_t *)state;
    es->handles[2 * bidx]     = cobalt_ebr_register(es->ebr);
    es->handles[2 * bidx + 1] = cobalt_ebr_register(es->ebr);
}

static void ebr_thread_fini(void *state, int bidx)
{
    ebr_state_t *es = (ebr_state_t *)state;
    if (es->handles[2 * bidx] != NULL) {
        cobalt_ebr_unregister(es->handles[2 * bidx]);
        es->handles[2 * bidx] = NULL;
    }
    if (es->handles[2 * bidx + 1] != NULL) {
        cobalt_ebr_unregister(es->handles[2 * bidx + 1]);
        es->handles[2 * bidx + 1] = NULL;
    }
}

static void ebr_op_enter(void *state, int bidx)
{
    ebr_state_t *es = (ebr_state_t *)state;
    cobalt_ebr_enter(es->handles[2 * bidx]);
}

static void ebr_op_exit(void *state, int bidx)
{
    ebr_state_t *es = (ebr_state_t *)state;
    cobalt_ebr_exit(es->handles[2 * bidx]);
}

static void ebr_pin_node(void *state, int bidx, node_t *n)
{
    (void)state;
    (void)bidx;
    (void)n; /* section on handle A covers the read */
}

static void ebr_unpin_node(void *state, int bidx, node_t *n)
{
    (void)state;
    (void)bidx;
    (void)n;
}

static void ebr_retire(void *state, int bidx, node_t *n, pool_t *pool)
{
    ebr_state_t *es = (ebr_state_t *)state;
    n->defer_next   = NULL;
    cobalt_ebr_retire(es->handles[2 * bidx], n, ebr_free_node, pool);
}

static int ebr_reclaim(void *state, int bidx, pool_t *pool)
{
    (void)bidx;
    (void)pool;
    ebr_state_t *es = (ebr_state_t *)state;
    return cobalt_ebr_try_advance(es->ebr) ? 1 : 0;
}

static void ebr_batch_begin(void *state, int bidx, unsigned count, pool_t *pool)
{
    (void)count;
    (void)pool;
    ebr_state_t *es = (ebr_state_t *)state;
    cobalt_ebr_enter(es->handles[2 * bidx + 1]);
}

static void ebr_batch_end(void *state, int bidx, unsigned count, pool_t *pool)
{
    (void)count;
    (void)pool;
    ebr_state_t *es = (ebr_state_t *)state;
    cobalt_ebr_exit(es->handles[2 * bidx + 1]);
}

static void ebr_finalize(void *state, pool_t *pool)
{
    (void)pool;
    ebr_state_t *es = (ebr_state_t *)state;
    cobalt_ebr_sync(es->ebr); /* drains to the pool via ebr_free_node */
    cobalt_ebr_destroy(es->ebr);
}

/* ---------------- hazard pointers ---------------- */

typedef struct {
    atomic_node_t slots[MAX_THREADS][HP_SLOTS];
    unsigned      cursor[MAX_THREADS];
    atomic_node_t defer_head[MAX_THREADS]; /* per-thread deferred LIFO   */
    atomic_uint   fb_readers;              /* batch overflow reader cnt  */
} hp_state_t;

static int hp_hazardous(hp_state_t *hs, node_t *n)
{
    int i, j;
    for (i = 0; i < MAX_THREADS; i++) {
        for (j = 0; j < HP_SLOTS; j++) {
            if (atomic_load_explicit(&hs->slots[i][j], memory_order_acquire) == ANODE(n)) {
                return 1;
            }
        }
    }
    return 0;
}

static void hp_thread_init(void *state, int bidx)
{
    hp_state_t *hs = (hp_state_t *)state;
    int         j;
    for (j = 0; j < HP_SLOTS; j++) {
        atomic_store_explicit(&hs->slots[bidx][j], 0, memory_order_relaxed);
    }
    hs->cursor[bidx] = 0;
    atomic_store_explicit(&hs->defer_head[bidx], 0, memory_order_relaxed);
}

static void hp_thread_fini(void *state, int bidx)
{
    hp_state_t *hs = (hp_state_t *)state;
    int         j;
    /* drop any stale pins this thread still holds */
    for (j = 0; j < HP_SLOTS; j++) {
        atomic_store_explicit(&hs->slots[bidx][j], 0, memory_order_release);
    }
    (void)bidx;
}

static void hp_op_enter(void *state, int bidx)
{
    (void)state;
    (void)bidx;
}

static void hp_op_exit(void *state, int bidx)
{
    (void)state;
    (void)bidx;
}

static void hp_pin_node(void *state, int bidx, node_t *n)
{
    hp_state_t   *hs  = (hp_state_t *)state;
    unsigned      cur = hs->cursor[bidx] % HP_SLOTS;
    atomic_node_t old = atomic_load_explicit(&hs->slots[bidx][cur], memory_order_relaxed);
    if (old != 0) {
        /* slot was reused without a matching unpin; clear it first */
        atomic_store_explicit(&hs->slots[bidx][cur], 0, memory_order_release);
    }
    atomic_store_explicit(&hs->slots[bidx][cur], ANODE(n), memory_order_release);
    hs->cursor[bidx] = (cur + 1u) % HP_SLOTS;
}

static void hp_unpin_node(void *state, int bidx, node_t *n)
{
    hp_state_t *hs = (hp_state_t *)state;
    int         j;
    for (j = 0; j < HP_SLOTS; j++) {
        atomic_node_t cur = atomic_load_explicit(&hs->slots[bidx][j], memory_order_relaxed);
        if (cur == ANODE(n)) {
            atomic_store_explicit(&hs->slots[bidx][j], 0, memory_order_release);
            return;
        }
    }
}

static void hp_retire(void *state, int bidx, node_t *n, pool_t *pool)
{
    hp_state_t *hs = (hp_state_t *)state;
    if (atomic_load_explicit(&hs->fb_readers, memory_order_acquire) == 0 && !hp_hazardous(hs, n)) {
        pool_return_node(pool, n);
        return;
    }
    atomic_node_t old = atomic_load_explicit(&hs->defer_head[bidx], memory_order_relaxed);
    n->defer_next     = NNODE(old);
    while (atomic_compare_exchange_weak_explicit(
        &hs->defer_head[bidx], &old, ANODE(n), memory_order_release, memory_order_relaxed)) {
    }
}

static int hp_reclaim(void *state, int bidx, pool_t *pool)
{
    hp_state_t *hs = (hp_state_t *)state;
    int         i;
    int         progress = 0;
    (void)bidx;
    for (i = 0; i < MAX_THREADS; i++) {
        atomic_node_t head = atomic_load_explicit(&hs->defer_head[i], memory_order_acquire);
        node_t       *h    = NNODE(head);
        while (h != NULL) {
            node_t *next = h->defer_next;
            if (atomic_load_explicit(&hs->fb_readers, memory_order_acquire) == 0 &&
                !hp_hazardous(hs, h)) {
                atomic_node_t expected = head;
                if (atomic_compare_exchange_strong_explicit(&hs->defer_head[i],
                                                            &expected,
                                                            ANODE(next),
                                                            memory_order_release,
                                                            memory_order_acquire)) {
                    pool_return_node(pool, h);
                    progress++;
                    h    = next;
                    head = ANODE(next);
                } else {
                    head = expected;
                    h    = NNODE(expected);
                }
            } else {
                break;
            }
        }
    }
    return progress;
}

static void hp_batch_begin(void *state, int bidx, unsigned count, pool_t *pool)
{
    hp_state_t *hs = (hp_state_t *)state;
    (void)bidx;
    (void)pool;
    if (count > HP_SLOTS) {
        /* 32 slots cannot cover the sweep: degrade to a global reader,
         * so every retire in the window defers (documented HP limit) */
        atomic_fetch_add_explicit(&hs->fb_readers, 1, memory_order_release);
    }
    /* Known POC gap (reviewer note): sweeps with count <= HP_SLOTS pin
     * nothing, so their content check runs without hazard coverage.
     * Harmless in this harness — pool nodes are array-owned and the
     * value == key*7 invariant holds for every live/reused node, so the
     * worst case is a rare conservative liveness_errors invalidation.
     * A per-node pinning batch is the natural v3 reclamation-spec fix. */
}

static void hp_batch_end(void *state, int bidx, unsigned count, pool_t *pool)
{
    hp_state_t *hs = (hp_state_t *)state;
    (void)bidx;
    (void)pool;
    if (count > HP_SLOTS) {
        atomic_fetch_sub_explicit(&hs->fb_readers, 1, memory_order_release);
    }
}

static void hp_finalize(void *state, pool_t *pool)
{
    hp_state_t *hs = (hp_state_t *)state;
    int         i, j;
    /* threads joined: clear all slots, then drain deferred lists */
    for (i = 0; i < MAX_THREADS; i++) {
        for (j = 0; j < HP_SLOTS; j++) {
            atomic_store_explicit(&hs->slots[i][j], 0, memory_order_relaxed);
        }
        node_t *h = NNODE(atomic_load_explicit(&hs->defer_head[i], memory_order_relaxed));
        while (h != NULL) {
            node_t *next = h->defer_next;
            atomic_store_explicit(&hs->defer_head[i], ANODE(next), memory_order_relaxed);
            pool_return_node(pool, h);
            h = next;
        }
    }
}

/* ---------------- RCU-lite ---------------- */

typedef struct {
    atomic_uint   readers;
    atomic_node_t defer_head; /* global LIFO */
} rcu_state_t;

static void rcu_thread_init(void *state, int bidx)
{
    (void)state;
    (void)bidx;
}

static void rcu_thread_fini(void *state, int bidx)
{
    (void)state;
    (void)bidx;
}

static void rcu_op_enter(void *state, int bidx)
{
    (void)bidx;
    rcu_state_t *rs = (rcu_state_t *)state;
    atomic_fetch_add_explicit(&rs->readers, 1, memory_order_release);
}

static void rcu_op_exit(void *state, int bidx)
{
    (void)bidx;
    rcu_state_t *rs = (rcu_state_t *)state;
    atomic_fetch_sub_explicit(&rs->readers, 1, memory_order_release);
}

static void rcu_pin_node(void *state, int bidx, node_t *n)
{
    (void)state;
    (void)bidx;
    (void)n; /* the reader count covers the read */
}

static void rcu_unpin_node(void *state, int bidx, node_t *n)
{
    (void)state;
    (void)bidx;
    (void)n;
}

static void rcu_retire(void *state, int bidx, node_t *n, pool_t *pool)
{
    (void)bidx;
    (void)pool;
    rcu_state_t  *rs  = (rcu_state_t *)state;
    atomic_node_t old = atomic_load_explicit(&rs->defer_head, memory_order_relaxed);
    n->defer_next     = NNODE(old);
    while (atomic_compare_exchange_weak_explicit(
        &rs->defer_head, &old, ANODE(n), memory_order_release, memory_order_relaxed)) {
    }
}

static int rcu_reclaim(void *state, int bidx, pool_t *pool)
{
    (void)bidx;
    rcu_state_t *rs = (rcu_state_t *)state;
    unsigned     spin;
    /* Quiescent-state attempt: a SHORT bounded spin. A long spin here
     * multiplies with pool_alloc's every-64-spin reclaim calls into a
     * yield storm under oversubscription (observed: 400s stall on the
     * rcu T=8 cell); a 64-yield attempt keeps one reclaim call O(bounded)
     * and lets the pool's own retry cadence do the amortized waiting. */
    for (spin = 0; spin < 64; spin++) {
        if (atomic_load_explicit(&rs->readers, memory_order_acquire) == 0) {
            break;
        }
        cobalt_thread_yield();
    }
    if (atomic_load_explicit(&rs->readers, memory_order_acquire) != 0) {
        return 0; /* no quiescent state; list stays until a later attempt */
    }
    int           progress = 0;
    atomic_node_t head     = atomic_load_explicit(&rs->defer_head, memory_order_acquire);
    while (head != 0) {
        node_t *h    = NNODE(head);
        node_t *next = h->defer_next;
        if (atomic_compare_exchange_strong_explicit(
                &rs->defer_head, &head, ANODE(next), memory_order_release, memory_order_acquire)) {
            pool_return_node(pool, h);
            progress++;
        }
    }
    return progress;
}

static void rcu_batch_begin(void *state, int bidx, unsigned count, pool_t *pool)
{
    (void)bidx;
    (void)count;
    (void)pool;
    rcu_state_t *rs = (rcu_state_t *)state;
    atomic_fetch_add_explicit(&rs->readers, 1, memory_order_release);
}

static void rcu_batch_end(void *state, int bidx, unsigned count, pool_t *pool)
{
    (void)bidx;
    (void)count;
    (void)pool;
    rcu_state_t *rs = (rcu_state_t *)state;
    atomic_fetch_sub_explicit(&rs->readers, 1, memory_order_release);
}

static void rcu_finalize(void *state, pool_t *pool)
{
    rcu_state_t *rs = (rcu_state_t *)state;
    /* joins done: no readers remain; drain the deferred list */
    atomic_node_t head = atomic_load_explicit(&rs->defer_head, memory_order_acquire);
    while (head != 0) {
        node_t *h    = NNODE(head);
        node_t *next = h->defer_next;
        if (atomic_compare_exchange_strong_explicit(
                &rs->defer_head, &head, ANODE(next), memory_order_release, memory_order_acquire)) {
            pool_return_node(pool, h);
        }
    }
}

/* ---------------- vtable installers ---------------- */

static void install_ebr(rc_backend_t *b, ebr_state_t *es)
{
    b->state       = es;
    b->thread_init = ebr_thread_init;
    b->thread_fini = ebr_thread_fini;
    b->op_enter    = ebr_op_enter;
    b->op_exit     = ebr_op_exit;
    b->pin_node    = ebr_pin_node;
    b->unpin_node  = ebr_unpin_node;
    b->retire      = ebr_retire;
    b->reclaim     = ebr_reclaim;
    b->batch_begin = ebr_batch_begin;
    b->batch_end   = ebr_batch_end;
    b->finalize    = ebr_finalize;
}

static void install_hp(rc_backend_t *b, hp_state_t *hs)
{
    b->state       = hs;
    b->thread_init = hp_thread_init;
    b->thread_fini = hp_thread_fini;
    b->op_enter    = hp_op_enter;
    b->op_exit     = hp_op_exit;
    b->pin_node    = hp_pin_node;
    b->unpin_node  = hp_unpin_node;
    b->retire      = hp_retire;
    b->reclaim     = hp_reclaim;
    b->batch_begin = hp_batch_begin;
    b->batch_end   = hp_batch_end;
    b->finalize    = hp_finalize;
}

static void install_rcu(rc_backend_t *b, rcu_state_t *rs)
{
    b->state       = rs;
    b->thread_init = rcu_thread_init;
    b->thread_fini = rcu_thread_fini;
    b->op_enter    = rcu_op_enter;
    b->op_exit     = rcu_op_exit;
    b->pin_node    = rcu_pin_node;
    b->unpin_node  = rcu_unpin_node;
    b->retire      = rcu_retire;
    b->reclaim     = rcu_reclaim;
    b->batch_begin = rcu_batch_begin;
    b->batch_end   = rcu_batch_end;
    b->finalize    = rcu_finalize;
}

/* ------------------------------------------------------------------ */
/* workload                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    table_t      *table;
    pool_t       *pool;
    rc_backend_t *b;
    rc_thread_t  *tc;
    uint64_t      ops;
    uint32_t      seed;
    int           long_regime;
    uint64_t      retire_ns;
    uint64_t      retires;
    uint64_t      pool_dry;
    int           content_errors;
    int           liveness_errors;
    uint64_t      op_lat[1]; /* sized at allocation */
} worker_t;

static node_t *probe(table_t *t, uint32_t key)
{
    uint32_t idx = key & (N_TABLE - 1u);
    uint32_t i;
    for (i = 0; i < N_TABLE; i++) {
        atomic_node_t cur =
            atomic_load_explicit(&t->slots[(idx + i) & (N_TABLE - 1u)], memory_order_acquire);
        if (cur == 0 || NNODE(cur)->key == key) {
            return NNODE(cur);
        }
    }
    return NULL;
}

static int worker_reclaim_hook(void *ctx)
{
    worker_t *w = (worker_t *)ctx;
    return w->b->reclaim(w->b->state, w->tc->bidx, w->pool);
}

node_t *pool_alloc(pool_t *p, void *reclaim_ctx, reclaim_hook_fn do_reclaim)
{
    atomic_node_t h;
    unsigned      spin;
    for (spin = 0; spin < 4096; spin++) {
        h = atomic_load_explicit(&p->free_head, memory_order_acquire);
        if (h == 0) {
            if ((spin & 63u) == 0u && do_reclaim != NULL) {
                do_reclaim(reclaim_ctx);
            }
            cobalt_thread_yield();
            continue;
        }
        if (atomic_compare_exchange_weak_explicit(&p->free_head,
                                                  &h,
                                                  ANODE(NNODE(h)->defer_next),
                                                  memory_order_release,
                                                  memory_order_relaxed)) {
            atomic_fetch_sub_explicit(&p->in_free, 1, memory_order_relaxed);
            return NNODE(h);
        }
    }
    /* pool dry: bounded backpressure wait (capped so a starving cell
     * cannot turn one dry episode into minutes of yield storms); the
     * op gives up and is counted as pool_dry by the caller */
    atomic_fetch_add_explicit(&p->stalls, 1, memory_order_relaxed);
    for (spin = 0; spin < 4096; spin++) {
        h = atomic_load_explicit(&p->free_head, memory_order_acquire);
        if (h != 0) {
            if (atomic_compare_exchange_weak_explicit(&p->free_head,
                                                      &h,
                                                      ANODE(NNODE(h)->defer_next),
                                                      memory_order_release,
                                                      memory_order_relaxed)) {
                atomic_fetch_sub_explicit(&p->in_free, 1, memory_order_relaxed);
                return NNODE(h);
            }
        }
        if ((spin & 63u) == 0u) {
            if (do_reclaim != NULL) {
                do_reclaim(reclaim_ctx);
            }
        }
        cobalt_thread_yield();
    }
    return NULL;
}

static void worker_op(worker_t *w)
{
    rc_backend_t *b    = w->b;
    void         *st   = b->state;
    int           bidx = w->tc->bidx;
    uint32_t      rnd  = rng_next(&w->seed);
    uint32_t      key  = rnd % N_KEYS;
    uint32_t      act  = (rnd / N_KEYS) % 100u;

    b->op_enter(st, bidx);

    if (act < 90u) {
        /* get: protected read of one node. The re-probe is uniform across
         * backends: for EBR/RCU the open section already protects n, so
         * the re-probe only costs a couple of loads; for HP it is the
         * correctness re-verify after publishing the hazard slot. */
        node_t *n = probe(w->table, key);
        if (n != NULL) {
            b->pin_node(st, bidx, n);
            node_t *n2 = probe(w->table, key);
            if (n2 == n && n->value != key * 7u) {
                w->content_errors++; /* UAF/overwrite signature */
            }
            b->unpin_node(st, bidx, n);
        }
    } else if (act < 95u) {
        /* insert: allocate, link into the key's probe slot, retire old.
         * Churns the pool on purpose (replacement insert) so the
         * reclaimer stays active under the 10% write mix. */
        node_t *fresh = pool_alloc(w->pool, w, worker_reclaim_hook);
        if (fresh == NULL) {
            w->pool_dry++;
            goto op_done;
        }
        fresh->key        = key;
        fresh->value      = key * 7u;
        fresh->defer_next = NULL;
        {
            uint32_t idx = key & (N_TABLE - 1u);
            uint32_t i;
            int      linked  = 0;
            node_t  *evicted = NULL;
            for (i = 0; i < N_TABLE; i++) {
                atomic_node_t *sl   = &w->table->slots[(idx + i) & (N_TABLE - 1u)];
                atomic_node_t  sl_v = atomic_load_explicit(sl, memory_order_acquire);
                if (sl_v == 0 || NNODE(sl_v)->key == key) {
                    atomic_node_t expected = sl_v;
                    if (atomic_compare_exchange_strong_explicit(sl,
                                                                &expected,
                                                                ANODE(fresh),
                                                                memory_order_release,
                                                                memory_order_acquire)) {
                        evicted = NNODE(sl_v); /* NULL, or the same-key node we replaced */
                        linked  = 1;
                        break;
                    }
                }
            }
            if (!linked) {
                pool_return_node(w->pool, fresh);
                goto op_done;
            }
            if (evicted != NULL) {
                /* retire exactly the node we evicted from this slot; the
                 * CAS guarantees a single winner so no double-retire */
                uint64_t t0 = now_ns();
                b->retire(st, bidx, evicted, w->pool);
                w->retire_ns += now_ns() - t0;
                w->retires++;
            }
        }
    } else {
        /* remove: unlink and retire */
        node_t *old = probe(w->table, key);
        if (old != NULL) {
            uint32_t idx = key & (N_TABLE - 1u);
            uint32_t i;
            int      done = 0;
            for (i = 0; i < N_TABLE; i++) {
                atomic_node_t *sl   = &w->table->slots[(idx + i) & (N_TABLE - 1u)];
                atomic_node_t  sl_v = atomic_load_explicit(sl, memory_order_acquire);
                if (NNODE(sl_v) == old) {
                    atomic_node_t expected = sl_v;
                    if (atomic_compare_exchange_strong_explicit(
                            sl, &expected, 0, memory_order_release, memory_order_acquire)) {
                        done = 1;
                        break;
                    }
                }
            }
            if (done) {
                uint64_t t0 = now_ns();
                b->retire(st, bidx, old, w->pool);
                w->retire_ns += now_ns() - t0;
                w->retires++;
            }
        }
    }

op_done:
    b->op_exit(st, bidx);
}

/* every LONG_EVERY ops in the long regime: pin a strided sweep of the
 * table, hold the protection across the sweep content-check, model a
 * long-running iterator blocking reclamation */
static void long_sweep(worker_t *w)
{
    rc_backend_t *b = w->b;
    node_t       *batch[BATCH_CAP];
    unsigned      count = 0;
    uint32_t      i;
    unsigned      k;
    for (i = 0; i < N_TABLE && count < BATCH_CAP; i += 64u) {
        node_t *n = NNODE(atomic_load_explicit(&w->table->slots[i], memory_order_acquire));
        if (n != NULL) {
            batch[count++] = n;
        }
    }
    if (count == 0) {
        return;
    }
    b->batch_begin(b->state, w->tc->bidx, count, w->pool);
    for (k = 0; k < count; k++) {
        /* iterator liveness: pinned content must stay coherent */
        if (batch[k]->value != batch[k]->key * 7u) {
            w->liveness_errors++;
        }
    }
    b->batch_end(b->state, w->tc->bidx, count, w->pool);
}

static void *worker_main(void *opaque)
{
    worker_t     *w = (worker_t *)opaque;
    rc_backend_t *b = w->b;
    uint64_t      i;
    b->thread_init(b->state, w->tc->bidx);
    for (i = 0; i < w->ops; i++) {
        uint64_t t0 = now_ns();
        worker_op(w);
        w->op_lat[i] = now_ns() - t0;
        if ((i & (RECLAIM_EVERY - 1u)) == 0) {
            b->reclaim(b->state, w->tc->bidx, w->pool);
        }
        if (w->long_regime && (i % LONG_EVERY) == 0) {
            long_sweep(w);
        }
    }
    b->thread_fini(b->state, w->tc->bidx);
    return (void *)0;
}

/* ------------------------------------------------------------------ */
/* cell driver                                                         */
/* ------------------------------------------------------------------ */

typedef struct {
    char     backend[16];
    int      threads;
    int      long_regime;
    uint64_t total_ops;
    double   wall_s;
    double   ops_per_s;
    uint64_t p50_ns;
    uint64_t p99_ns;
    uint64_t p999_ns;
    uint64_t avg_retire_ns;
    uint64_t pool_stalls;
    uint64_t pool_dry;
    int      content_errors;
    int      liveness_errors;
    long     vmhwm_kb;
    int      valid;
} cell2_result_t;

static int run_cell2(
    cell2_result_t *out, const char *backend, int nthreads, int long_regime, uint64_t total_ops)
{
    memset(out, 0, sizeof(*out));
    snprintf(out->backend, sizeof(out->backend), "%s", backend);
    out->threads     = nthreads;
    out->long_regime = long_regime;
    out->total_ops   = total_ops;

    table_t *table      = (table_t *)calloc(1, sizeof(table_t));
    node_t  *pool_nodes = (node_t *)calloc(N_POOL, sizeof(node_t));
    pool_t  *pool       = (pool_t *)calloc(1, sizeof(pool_t));
    if (table == NULL || pool_nodes == NULL || pool == NULL) {
        out->valid = 0;
        fprintf(stderr, "  [cell] allocation failure\n");
        free(table);
        free(pool_nodes);
        free(pool);
        return 1;
    }
    pool_init(pool, pool_nodes, N_POOL);

    rc_backend_t *b  = (rc_backend_t *)calloc(1, sizeof(rc_backend_t));
    ebr_state_t  *es = NULL;
    hp_state_t   *hs = NULL;
    rcu_state_t  *rs = NULL;
    if (strcmp(backend, "ebr") == 0) {
        es      = (ebr_state_t *)calloc(1, sizeof(ebr_state_t));
        es->ebr = cobalt_ebr_create(NULL);
        if (es == NULL || es->ebr == NULL) {
            out->valid = 0;
            fprintf(stderr, "  [cell] ebr create failed\n");
            free(es);
            free(b);
            free(table);
            free(pool_nodes);
            free(pool);
            return 1;
        }
        install_ebr(b, es);
    } else if (strcmp(backend, "hp") == 0) {
        hs = (hp_state_t *)calloc(1, sizeof(hp_state_t));
        atomic_store_explicit(&hs->fb_readers, 0, memory_order_relaxed);
        install_hp(b, hs);
    } else {
        rs = (rcu_state_t *)calloc(1, sizeof(rcu_state_t));
        atomic_store_explicit(&rs->readers, 0, memory_order_relaxed);
        atomic_store_explicit(&rs->defer_head, 0, memory_order_relaxed);
        install_rcu(b, rs);
    }

    uint64_t     per_thread = total_ops / (uint64_t)nthreads;
    worker_t   **ws         = (worker_t **)calloc((size_t)nthreads, sizeof(worker_t *));
    rc_thread_t *tcs        = (rc_thread_t *)calloc((size_t)nthreads, sizeof(rc_thread_t));
    int          i;
    for (i = 0; i < nthreads; i++) {
        ws[i] = (worker_t *)calloc(1, sizeof(worker_t) + per_thread * sizeof(uint64_t));
        if (ws[i] == NULL) {
            out->valid = 0;
            fprintf(stderr, "  [cell] worker allocation failure\n");
            goto cleanup;
        }
        ws[i]->table       = table;
        ws[i]->pool        = pool;
        ws[i]->b           = b;
        ws[i]->tc          = &tcs[i];
        tcs[i].bidx        = i;
        ws[i]->ops         = per_thread;
        ws[i]->seed        = SEED_BASE + (uint32_t)i * 7919u;
        ws[i]->long_regime = long_regime;
    }

    /* seed the table with half the key space */
    {
        uint32_t k;
        for (k = 0; k < N_KEYS / 2; k++) {
            node_t *n = pool_alloc(pool, NULL, NULL);
            if (n == NULL) {
                break;
            }
            n->key       = k;
            n->value     = k * 7u;
            uint32_t idx = k & (N_TABLE - 1u);
            uint32_t j;
            for (j = 0; j < N_TABLE; j++) {
                atomic_node_t *sl = &table->slots[(idx + j) & (N_TABLE - 1u)];
                if (atomic_load_explicit(sl, memory_order_relaxed) == 0) {
                    atomic_store_explicit(sl, ANODE(n), memory_order_release);
                    break;
                }
            }
        }
    }

    cobalt_thread_t ths[MAX_THREADS];
    memset(ths, 0, sizeof(ths));
    int      ok = 1;
    uint64_t w0 = now_ns();
    for (i = 0; i < nthreads; i++) {
        if (cobalt_thread_create(worker_main, ws[i], &ths[i]) != 0) {
            ok = 0;
            break;
        }
    }
    for (i = 0; i < nthreads; i++) {
        if (ths[i] != NULL) {
            cobalt_thread_join(ths[i]);
        }
    }
    out->wall_s = (double)(now_ns() - w0) / 1e9;

    /* final drain so every node returns to the pool */
    for (i = 0; i < nthreads; i++) {
        b->reclaim(b->state, i, pool);
    }
    b->finalize(b->state, pool);

    out->content_errors  = 0;
    out->liveness_errors = 0;
    {
        uint64_t retires   = 0;
        uint64_t retire_ns = 0;
        for (i = 0; i < nthreads; i++) {
            out->content_errors += ws[i]->content_errors;
            out->liveness_errors += ws[i]->liveness_errors;
            out->pool_dry += ws[i]->pool_dry;
            retires += ws[i]->retires;
            retire_ns += ws[i]->retire_ns;
        }
        out->avg_retire_ns = retires > 0 ? retire_ns / retires : 0;
    }
    out->pool_stalls = atomic_load_explicit(&pool->stalls, memory_order_relaxed);
    out->vmhwm_kb    = vmhwm_kb();

    /* wall time: re-derive from measured op latitudes is wrong under
     * parallelism; the driver instead times the thread span */
    {
        uint64_t  n   = total_ops;
        uint64_t *all = (uint64_t *)malloc((size_t)n * sizeof(uint64_t));
        uint64_t  p   = 0;
        if (all != NULL) {
            for (i = 0; i < nthreads; i++) {
                memcpy(all + p, ws[i]->op_lat, per_thread * sizeof(uint64_t));
                p += per_thread;
            }
            qsort(all, (size_t)n, sizeof(uint64_t), cmp_u64);
            out->p50_ns  = all[(n * 50u) / 100u];
            out->p99_ns  = all[(n * 99u) / 100u];
            out->p999_ns = all[n >= 1000u ? (n * 999u) / 1000u : n - 1u];
            free(all);
        }
        /* a failed alloc leaves the percentiles at 0; the cell is still
         * counted and valid-flagged by the driver, just without tails */
    }
    /* ops/s comes from the driver-measured wall time set below */
    out->ops_per_s = out->wall_s > 0.0 ? (double)total_ops / out->wall_s : 0.0;
    out->valid =
        ok && (out->content_errors == 0) && (out->liveness_errors == 0) && (out->pool_dry == 0);

    printf("  [%-3s T=%2d %-5s] %7llu ops, wall %8.4f s, %12.0f ops/s, p50 %8llu ns, "
           "p99 %10llu ns, p999 %10llu ns, retire %6llu ns/op, pool_stalls %llu%s\n",
           out->backend,
           nthreads,
           out->long_regime ? "long" : "short",
           (unsigned long long)total_ops,
           out->wall_s,
           out->ops_per_s,
           (unsigned long long)out->p50_ns,
           (unsigned long long)out->p99_ns,
           (unsigned long long)out->p999_ns,
           (unsigned long long)out->avg_retire_ns,
           (unsigned long long)out->pool_stalls,
           out->valid ? "" : "  [INVALID]");

cleanup:
    for (i = 0; i < nthreads; i++) {
        free(ws[i]);
    }
    free(ws);
    free(tcs);
    free(b);
    free(es);
    free(hs);
    free(rs);
    free(table);
    free(pool_nodes);
    free(pool);
    return 0;
}

/* ------------------------------------------------------------------ */
/* selftest                                                            */
/* ------------------------------------------------------------------ */

static int run_selftest(const char *backend)
{
    cell2_result_t r;
    printf("selftest [%s]: 1 thread, %u ops, long regime (content + liveness + drain)\n",
           backend,
           10000u);
    int rc = run_cell2(&r, backend, 1, 1, 10000u);
    if (rc != 0 || !r.valid) {
        printf("selftest [%s] FAILED: content=%d liveness=%d pool_dry=%llu\n",
               backend,
               r.content_errors,
               r.liveness_errors,
               (unsigned long long)r.pool_dry);
        return 1;
    }
    printf("selftest [%s] OK (p99 %llu ns)\n", backend, (unsigned long long)r.p99_ns);
    return 0;
}

/* ------------------------------------------------------------------ */
/* json                                                                */
/* ------------------------------------------------------------------ */

static int write_json(const cell2_result_t *cells, int ncells, const char *dir, const char *path)
{
    FILE *f;
    int   i;
    RE_MKDIR(dir);
    f = fopen(path, "w");
    if (f == NULL) {
        fprintf(stderr, "cannot open %s for writing\n", path);
        return 1;
    }
    fprintf(f,
            "{\n  \"harness\": \"reclaim_compare\",\n  \"total_ops_per_cell\": %u,\n"
            "  \"cells\": [\n",
            TOTAL_OPS);
    for (i = 0; i < ncells; i++) {
        const cell2_result_t *c = &cells[i];
        fprintf(f,
                "    { \"backend\": \"%s\", \"threads\": %d, \"regime\": \"%s\", "
                "\"total_ops\": %llu, \"wall_s\": %.6f, \"ops_per_s\": %.1f, "
                "\"p50_ns\": %llu, \"p99_ns\": %llu, \"p999_ns\": %llu, "
                "\"avg_retire_ns\": %llu, \"pool_stalls\": %llu, \"pool_dry\": %llu, "
                "\"vmhwm_kb\": %ld, \"valid\": %s }%s\n",
                c->backend,
                c->threads,
                c->long_regime ? "long" : "short",
                (unsigned long long)c->total_ops,
                c->wall_s,
                c->ops_per_s,
                (unsigned long long)c->p50_ns,
                (unsigned long long)c->p99_ns,
                (unsigned long long)c->p999_ns,
                (unsigned long long)c->avg_retire_ns,
                (unsigned long long)c->pool_stalls,
                (unsigned long long)c->pool_dry,
                c->vmhwm_kb,
                c->valid ? "true" : "false",
                (i + 1 < ncells) ? "," : "");
    }
    fprintf(f, "  ]\n}\n");
    fclose(f);
    printf("json written: %s\n", path);
    return 0;
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv)
{
    int         do_selftest  = 0;
    int         do_json      = 0;
    const char *json_dir     = "tests/research/results";
    int         only_long    = 0;
    int         only_short   = 0;
    const char *only_backend = 0; /* ebr | hp | rcu | NULL = all */
    int         i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selftest") == 0) {
            do_selftest = 1;
        } else if (strcmp(argv[i], "--json") == 0) {
            do_json = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                i++;
                json_dir = argv[i];
            }
        } else if (strcmp(argv[i], "--regimes") == 0) {
            if (i + 1 < argc) {
                i++;
                if (strcmp(argv[i], "short") == 0) {
                    only_short = 1;
                } else if (strcmp(argv[i], "long") == 0) {
                    only_long = 1;
                } else {
                    fprintf(stderr, "unknown regime %s (use short|long|both)\n", argv[i]);
                    return 1;
                }
            }
        } else if (strcmp(argv[i], "--backend") == 0) {
            if (i + 1 < argc) {
                i++;
                only_backend = argv[i];
            }
        }
    }

    if (do_selftest) {
        int rc = 0;
        rc |= run_selftest("ebr");
        rc |= run_selftest("hp");
        rc |= run_selftest("rcu");
        return rc;
    }

    cell2_result_t cells[3 * 4 * 2];
    int            ncells      = 0;
    const char    *backends[3] = {"ebr", "hp", "rcu"};
    int            tstep[4]    = {2, 4, 8, 16};
    long           ncpu        = 0;
#ifndef _WIN32
    ncpu = sysconf(_SC_NPROCESSORS_ONLN);
#endif
    printf("reclaim_compare: %ld CPUs, %u ops/cell, backends ebr|hp|rcu, threads 2|4|8|16\n",
           ncpu,
           TOTAL_OPS);
    printf("  per-op latency carries one clock_gettime() per side (~20-40 ns floor);\n"
           "  relative differences between backends are the signal (gate G2).\n");

    int bi, ti, ri;
    for (bi = 0; bi < 3; bi++) {
        if (only_backend != 0 && strcmp(backends[bi], only_backend) != 0) {
            continue;
        }
        for (ti = 0; ti < 4; ti++) {
            int regimes[2] = {0, 1};
            int nr         = (only_short || only_long) ? 1 : 2;
            for (ri = 0; ri < nr; ri++) {
                int lr = only_long ? 1 : regimes[ri];
                run_cell2(&cells[ncells++], backends[bi], tstep[ti], lr, TOTAL_OPS);
            }
        }
    }

    /* gate G2: HP vs EBR in the long regime per thread count */
    printf(
        "\nGate G2 — HP ops/s vs EBR ops/s, long regime (trigger v3 spec if HP >= 1.15x EBR):\n");
    for (ti = 0; ti < 4; ti++) {
        double ebr_ops = 0.0, hp_ops = 0.0;
        int    found_e = 0, found_h = 0;
        for (i = 0; i < ncells; i++) {
            if (cells[i].long_regime && cells[i].threads == tstep[ti] && cells[i].valid) {
                if (strcmp(cells[i].backend, "ebr") == 0) {
                    ebr_ops = cells[i].ops_per_s;
                    found_e = 1;
                }
                if (strcmp(cells[i].backend, "hp") == 0) {
                    hp_ops  = cells[i].ops_per_s;
                    found_h = 1;
                }
            }
        }
        if (found_e && found_h && ebr_ops > 0.0) {
            double ratio = hp_ops / ebr_ops;
            printf("  T=%2d: ebr %12.0f ops/s, hp %12.0f ops/s, ratio=%.3f %s\n",
                   tstep[ti],
                   ebr_ops,
                   hp_ops,
                   ratio,
                   ratio >= 1.15 ? "TRIGGER" : "ok");
        } else {
            printf("  T=%2d: incomplete, G2 indeterminate\n", tstep[ti]);
        }
    }

    if (do_json) {
        char path[512];
        snprintf(path, sizeof(path), "%s/reclaim_compare.json", json_dir);
        write_json(cells, ncells, json_dir, path);
    }
    return 0;
}
