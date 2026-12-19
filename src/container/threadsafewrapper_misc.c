/**
 * @file threadsafewrapper_misc.c
 * @brief Thread-safe container wrappers (queue, stack, treemap and set)
 * @details Wraps core containers with mutex locking for concurrent access.
 */

#include "cobalt/container/deque.h"
#include "cobalt/container/queue.h"
#include "cobalt/container/set.h"
#include "cobalt/container/stack.h"
#include "cobalt/container/threadsafewrapper.h"
#include "cobalt/container/treemap.h"
#include "cobalt/runtime/error.h"
#include <stdlib.h>
#include <string.h>

/* ======================================================================== */
/* Thread-Safe Queue                                                         */
/* ========================================================================= */

struct cobalt_tsqueue {
    cobalt_mutex_t     *mutex;
    cobalt_queue_t     *q;
    cobalt_allocator_t *alloc;
};

cobalt_tsqueue_t *cobalt_tsqueue_create(void)
{
    return cobalt_tsqueue_create_with_allocator(cobalt_allocator_get_system());
}

cobalt_tsqueue_t *cobalt_tsqueue_create_with_allocator(cobalt_allocator_t *alloc)
{
    if (!alloc) {
        return NULL;
    }
    cobalt_mutex_t *mutex = cobalt_mutex_create();
    if (!mutex) {
        return NULL;
    }
    cobalt_tsqueue_t *ts = (cobalt_tsqueue_t *)alloc->alloc(alloc, sizeof(cobalt_tsqueue_t));
    if (!ts) {
        cobalt_mutex_destroy(mutex);
        return NULL;
    }
    ts->q = cobalt_queue_create_with_allocator(alloc);
    if (!ts->q) {
        alloc->free(alloc, ts);
        cobalt_mutex_destroy(mutex);
        return NULL;
    }
    ts->mutex = mutex;
    ts->alloc = alloc;
    return ts;
}

void cobalt_tsqueue_destroy(cobalt_tsqueue_t *q)
{
    if (!q) {
        return;
    }
    cobalt_queue_destroy(q->q);
    cobalt_mutex_destroy(q->mutex);
    q->alloc->free(q->alloc, q);
}

int cobalt_tsqueue_enqueue(cobalt_tsqueue_t *q, void *item)
{
    if (!q) {
        return -1;
    }
    cobalt_mutex_lock(q->mutex);
    int ret = cobalt_queue_enqueue(q->q, item);
    cobalt_mutex_unlock(q->mutex);
    return ret;
}

void *cobalt_tsqueue_dequeue(cobalt_tsqueue_t *q)
{
    if (!q) {
        return NULL;
    }
    cobalt_mutex_lock(q->mutex);
    void *item = cobalt_queue_dequeue(q->q);
    cobalt_mutex_unlock(q->mutex);
    return item;
}

void *cobalt_tsqueue_peek(const cobalt_tsqueue_t *q)
{
    if (!q) {
        return NULL;
    }
    cobalt_mutex_lock(q->mutex);
    void *item = cobalt_queue_peek(q->q);
    cobalt_mutex_unlock(q->mutex);
    return item;
}

size_t cobalt_tsqueue_size(const cobalt_tsqueue_t *q)
{
    if (!q) {
        return 0;
    }
    cobalt_mutex_lock(q->mutex);
    size_t sz = cobalt_queue_size(q->q);
    cobalt_mutex_unlock(q->mutex);
    return sz;
}

int cobalt_tsqueue_is_empty(const cobalt_tsqueue_t *q)
{
    if (!q) {
        return 1;
    }
    cobalt_mutex_lock(q->mutex);
    int empty = cobalt_queue_is_empty(q->q);
    cobalt_mutex_unlock(q->mutex);
    return empty;
}

/* ======================================================================== */
/* Thread-Safe Stack                                                         */
/* ========================================================================= */

struct cobalt_tsstack {
    cobalt_mutex_t     *mutex;
    cobalt_stack_t     *s;
    cobalt_allocator_t *alloc;
};

cobalt_tsstack_t *cobalt_tsstack_create(void)
{
    return cobalt_tsstack_create_with_allocator(cobalt_allocator_get_system());
}

cobalt_tsstack_t *cobalt_tsstack_create_with_allocator(cobalt_allocator_t *alloc)
{
    if (!alloc) {
        return NULL;
    }
    cobalt_mutex_t *mutex = cobalt_mutex_create();
    if (!mutex) {
        return NULL;
    }
    cobalt_tsstack_t *ts = (cobalt_tsstack_t *)alloc->alloc(alloc, sizeof(cobalt_tsstack_t));
    if (!ts) {
        cobalt_mutex_destroy(mutex);
        return NULL;
    }
    ts->s = cobalt_stack_create_with_allocator(alloc);
    if (!ts->s) {
        alloc->free(alloc, ts);
        cobalt_mutex_destroy(mutex);
        return NULL;
    }
    ts->mutex = mutex;
    ts->alloc = alloc;
    return ts;
}

void cobalt_tsstack_destroy(cobalt_tsstack_t *s)
{
    if (!s) {
        return;
    }
    cobalt_stack_destroy(s->s);
    cobalt_mutex_destroy(s->mutex);
    s->alloc->free(s->alloc, s);
}

int cobalt_tsstack_push(cobalt_tsstack_t *s, void *item)
{
    if (!s) {
        return -1;
    }
    cobalt_mutex_lock(s->mutex);
    int ret = cobalt_stack_push(s->s, item);
    cobalt_mutex_unlock(s->mutex);
    return ret;
}

void *cobalt_tsstack_pop(cobalt_tsstack_t *s)
{
    if (!s) {
        return NULL;
    }
    cobalt_mutex_lock(s->mutex);
    void *item = cobalt_stack_pop(s->s);
    cobalt_mutex_unlock(s->mutex);
    return item;
}

void *cobalt_tsstack_peek(const cobalt_tsstack_t *s)
{
    if (!s) {
        return NULL;
    }
    cobalt_mutex_lock(s->mutex);
    void *item = cobalt_stack_peek(s->s);
    cobalt_mutex_unlock(s->mutex);
    return item;
}

size_t cobalt_tsstack_size(const cobalt_tsstack_t *s)
{
    if (!s) {
        return 0;
    }
    cobalt_mutex_lock(s->mutex);
    size_t sz = cobalt_stack_size(s->s);
    cobalt_mutex_unlock(s->mutex);
    return sz;
}

int cobalt_tsstack_is_empty(const cobalt_tsstack_t *s)
{
    if (!s) {
        return 1;
    }
    cobalt_mutex_lock(s->mutex);
    int empty = cobalt_stack_is_empty(s->s);
    cobalt_mutex_unlock(s->mutex);
    return empty;
}

/* ======================================================================== */
/* Thread-Safe TreeMap                                                       */
/* ========================================================================= */

struct cobalt_tstreemap {
    cobalt_mutex_t     *mutex;
    cobalt_treemap_t   *m;
    cobalt_allocator_t *alloc;
};

cobalt_tstreemap_t *cobalt_tstreemap_create(void)
{
    return cobalt_tstreemap_create_with_allocator(cobalt_allocator_get_system());
}

cobalt_tstreemap_t *cobalt_tstreemap_create_ext(cobalt_compare_func_t compare_func)
{
    (void)compare_func;
    return cobalt_tstreemap_create();
}

cobalt_tstreemap_t *cobalt_tstreemap_create_with_allocator(cobalt_allocator_t *alloc)
{
    if (!alloc) {
        return NULL;
    }
    cobalt_mutex_t *mutex = cobalt_mutex_create();
    if (!mutex) {
        return NULL;
    }
    cobalt_tstreemap_t *ts = (cobalt_tstreemap_t *)alloc->alloc(alloc, sizeof(cobalt_tstreemap_t));
    if (!ts) {
        cobalt_mutex_destroy(mutex);
        return NULL;
    }
    ts->m = cobalt_treemap_create_with_allocator(alloc);
    if (!ts->m) {
        alloc->free(alloc, ts);
        cobalt_mutex_destroy(mutex);
        return NULL;
    }
    ts->mutex = mutex;
    ts->alloc = alloc;
    return ts;
}

void cobalt_tstreemap_destroy(cobalt_tstreemap_t *m)
{
    if (!m) {
        return;
    }
    cobalt_treemap_destroy(m->m);
    cobalt_mutex_destroy(m->mutex);
    m->alloc->free(m->alloc, m);
}

int cobalt_tstreemap_put(cobalt_tstreemap_t *m, const char *key, void *value)
{
    if (!m || !key) {
        return -1;
    }
    cobalt_mutex_lock(m->mutex);
    int ret = cobalt_treemap_put(m->m, key, value);
    cobalt_mutex_unlock(m->mutex);
    return ret;
}

void *cobalt_tstreemap_get(const cobalt_tstreemap_t *m, const char *key)
{
    if (!m || !key) {
        return NULL;
    }
    cobalt_mutex_lock(m->mutex);
    void *val = cobalt_treemap_get(m->m, key);
    cobalt_mutex_unlock(m->mutex);
    return val;
}

int cobalt_tstreemap_remove(cobalt_tstreemap_t *m, const char *key)
{
    if (!m || !key) {
        return -1;
    }
    cobalt_mutex_lock(m->mutex);
    int ret = cobalt_treemap_remove(m->m, key);
    cobalt_mutex_unlock(m->mutex);
    return ret;
}

const char *cobalt_tstreemap_min_key(const cobalt_tstreemap_t *m)
{
    if (!m) {
        return NULL;
    }
    cobalt_mutex_lock(m->mutex);
    const char *k = cobalt_treemap_min_key(m->m);
    cobalt_mutex_unlock(m->mutex);
    return k;
}

const char *cobalt_tstreemap_max_key(const cobalt_tstreemap_t *m)
{
    if (!m) {
        return NULL;
    }
    cobalt_mutex_lock(m->mutex);
    const char *k = cobalt_treemap_max_key(m->m);
    cobalt_mutex_unlock(m->mutex);
    return k;
}

size_t cobalt_tstreemap_size(const cobalt_tstreemap_t *m)
{
    if (!m) {
        return 0;
    }
    cobalt_mutex_lock(m->mutex);
    size_t sz = cobalt_treemap_size(m->m);
    cobalt_mutex_unlock(m->mutex);
    return sz;
}

/* ======================================================================== */
/* Thread-Safe Set                                                           */
/* ========================================================================= */

struct cobalt_tsset {
    cobalt_mutex_t     *mutex;
    cobalt_set_t       *s;
    cobalt_allocator_t *alloc;
};

cobalt_tsset_t *cobalt_tsset_create(size_t initial_capacity)
{
    return cobalt_tsset_create_with_allocator(initial_capacity, cobalt_allocator_get_system());
}

cobalt_tsset_t *cobalt_tsset_create_with_allocator(size_t              initial_capacity,
                                                   cobalt_allocator_t *alloc)
{
    if (!alloc) {
        return NULL;
    }
    cobalt_mutex_t *mutex = cobalt_mutex_create();
    if (!mutex) {
        return NULL;
    }
    cobalt_tsset_t *ts = (cobalt_tsset_t *)alloc->alloc(alloc, sizeof(cobalt_tsset_t));
    if (!ts) {
        cobalt_mutex_destroy(mutex);
        return NULL;
    }
    ts->s = cobalt_set_create_with_allocator(initial_capacity, alloc);
    if (!ts->s) {
        alloc->free(alloc, ts);
        cobalt_mutex_destroy(mutex);
        return NULL;
    }
    ts->mutex = mutex;
    ts->alloc = alloc;
    return ts;
}

void cobalt_tsset_destroy(cobalt_tsset_t *s)
{
    if (!s) {
        return;
    }
    cobalt_set_destroy(s->s);
    cobalt_mutex_destroy(s->mutex);
    s->alloc->free(s->alloc, s);
}

int cobalt_tsset_insert(cobalt_tsset_t *s, void *item)
{
    if (!s) {
        return -1;
    }
    cobalt_mutex_lock(s->mutex);
    int ret = cobalt_set_insert(s->s, item);
    cobalt_mutex_unlock(s->mutex);
    return ret;
}

int cobalt_tsset_insert_ext(cobalt_tsset_t *s, const void *item, size_t item_len)
{
    if (!s) {
        return -1;
    }
    cobalt_mutex_lock(s->mutex);
    int ret = cobalt_set_insert_ext(s->s, item, item_len);
    cobalt_mutex_unlock(s->mutex);
    return ret;
}

int cobalt_tsset_remove(cobalt_tsset_t *s, void *item)
{
    if (!s) {
        return -1;
    }
    cobalt_mutex_lock(s->mutex);
    int ret = cobalt_set_remove(s->s, item);
    cobalt_mutex_unlock(s->mutex);
    return ret;
}

int cobalt_tsset_remove_ext(cobalt_tsset_t *s, const void *item, size_t item_len)
{
    if (!s) {
        return -1;
    }
    cobalt_mutex_lock(s->mutex);
    int ret = cobalt_set_remove_ext(s->s, item, item_len);
    cobalt_mutex_unlock(s->mutex);
    return ret;
}

int cobalt_tsset_contains(cobalt_tsset_t *s, void *item)
{
    if (!s) {
        return 0;
    }
    cobalt_mutex_lock(s->mutex);
    int found = cobalt_set_contains(s->s, item);
    cobalt_mutex_unlock(s->mutex);
    return found;
}

int cobalt_tsset_contains_ext(cobalt_tsset_t *s, const void *item, size_t item_len)
{
    if (!s) {
        return 0;
    }
    cobalt_mutex_lock(s->mutex);
    int found = cobalt_set_contains_ext(s->s, item, item_len);
    cobalt_mutex_unlock(s->mutex);
    return found;
}

size_t cobalt_tsset_size(const cobalt_tsset_t *s)
{
    if (!s) {
        return 0;
    }
    cobalt_mutex_lock(s->mutex);
    size_t sz = cobalt_set_size(s->s);
    cobalt_mutex_unlock(s->mutex);
    return sz;
}

int cobalt_tsset_is_empty(const cobalt_tsset_t *s)
{
    if (!s) {
        return 1;
    }
    cobalt_mutex_lock(s->mutex);
    int empty = cobalt_set_is_empty(s->s);
    cobalt_mutex_unlock(s->mutex);
    return empty;
}
