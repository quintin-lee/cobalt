/**
 * @file threadsafewrapper_seq.c
 * @brief Thread-safe container wrappers (list and deque)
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
/* Thread-Safe List                                                          */
/* ========================================================================= */

/**
 * @brief Opaque thread-safe list wrapper
 * @details Serializes every operation through the embedded mutex.
 */
struct cobalt_tslist {
    cobalt_mutex_t     *mutex;
    cobalt_list_t      *list;
    cobalt_allocator_t *alloc;
};

/**
 * @brief create thread-safe list using system allocator
 * @return new wrapper, or NULL on allocation failure
 */
cobalt_tslist_t *cobalt_tslist_create(void)
{
    return cobalt_tslist_create_with_allocator(cobalt_allocator_get_system());
}

/**
 * @brief create thread-safe list using given allocator
 * @param alloc allocator backing wrapper and list
 * @return new wrapper, or NULL on allocation failure
 */
cobalt_tslist_t *cobalt_tslist_create_with_allocator(cobalt_allocator_t *alloc)
{
    if (!alloc) {
        return NULL;
    }
    cobalt_mutex_t *mutex = cobalt_mutex_create();
    if (!mutex) {
        return NULL;
    }
    cobalt_tslist_t *ts = (cobalt_tslist_t *)alloc->alloc(alloc, sizeof(cobalt_tslist_t));
    if (!ts) {
        cobalt_mutex_destroy(mutex);
        return NULL;
    }
    ts->list = cobalt_list_create_with_allocator(alloc);
    if (!ts->list) {
        alloc->free(alloc, ts);
        cobalt_mutex_destroy(mutex);
        return NULL;
    }
    ts->mutex = mutex;
    ts->alloc = alloc;
    return ts;
}

/**
 * @brief destroy wrapper, list and mutex
 * @param list wrapper to destroy, NULL is no-op
 */
void cobalt_tslist_destroy(cobalt_tslist_t *list)
{
    if (!list) {
        return;
    }
    cobalt_list_destroy(list->list);
    cobalt_mutex_destroy(list->mutex);
    list->alloc->free(list->alloc, list);
}

/**
 * @brief push item at front under lock
 * @param list wrapper instance
 * @param item element to prepend
 * @return 0 on success, -1 on failure
 */
int cobalt_tslist_push_front(cobalt_tslist_t *list, void *item)
{
    if (!list) {
        return -1;
    }
    cobalt_mutex_lock(list->mutex);
    int ret = cobalt_list_push_front(list->list, item);
    cobalt_mutex_unlock(list->mutex);
    return ret;
}

/**
 * @brief push item at back under lock
 * @param list wrapper instance
 * @param item element to append
 * @return 0 on success, -1 on failure
 */
int cobalt_tslist_push_back(cobalt_tslist_t *list, void *item)
{
    if (!list) {
        return -1;
    }
    cobalt_mutex_lock(list->mutex);
    int ret = cobalt_list_push_back(list->list, item);
    cobalt_mutex_unlock(list->mutex);
    return ret;
}

/**
 * @brief pop front item under lock
 * @param list wrapper instance
 * @return front element, or NULL when empty
 */
void *cobalt_tslist_pop_front(cobalt_tslist_t *list)
{
    if (!list) {
        return NULL;
    }
    cobalt_mutex_lock(list->mutex);
    void *item = cobalt_list_pop_front(list->list);
    cobalt_mutex_unlock(list->mutex);
    return item;
}

/**
 * @brief pop back item under lock
 * @param list wrapper instance
 * @return back element, or NULL when empty
 */
void *cobalt_tslist_pop_back(cobalt_tslist_t *list)
{
    if (!list) {
        return NULL;
    }
    cobalt_mutex_lock(list->mutex);
    void *item = cobalt_list_pop_back(list->list);
    cobalt_mutex_unlock(list->mutex);
    return item;
}

/**
 * @brief fetch element by index under lock
 * @param list wrapper instance
 * @param index position to fetch
 * @return element pointer, or NULL when index out of range
 */
void *cobalt_tslist_get(const cobalt_tslist_t *list, size_t index)
{
    if (!list) {
        return NULL;
    }
    cobalt_mutex_lock(list->mutex);
    void *item = cobalt_list_get(list->list, index);
    cobalt_mutex_unlock(list->mutex);
    return item;
}

/**
 * @brief remove element at index under lock
 * @param list wrapper instance
 * @param index position to remove
 * @return 0 on success, -1 on failure
 */
int cobalt_tslist_remove_at(cobalt_tslist_t *list, size_t index)
{
    if (!list) {
        return -1;
    }
    cobalt_mutex_lock(list->mutex);
    int ret = cobalt_list_remove_at(list->list, index);
    cobalt_mutex_unlock(list->mutex);
    return ret;
}

/**
 * @brief report element count under lock
 * @param list wrapper instance
 * @return number of elements, zero for NULL wrapper
 */
size_t cobalt_tslist_size(const cobalt_tslist_t *list)
{
    if (!list) {
        return 0;
    }
    cobalt_mutex_lock(list->mutex);
    size_t sz = cobalt_list_size(list->list);
    cobalt_mutex_unlock(list->mutex);
    return sz;
}

/**
 * @brief report emptiness under lock
 * @param list wrapper instance
 * @return nonzero when empty, zero otherwise
 */
int cobalt_tslist_is_empty(const cobalt_tslist_t *list)
{
    if (!list) {
        return 1;
    }
    cobalt_mutex_lock(list->mutex);
    int empty = cobalt_list_is_empty(list->list);
    cobalt_mutex_unlock(list->mutex);
    return empty;
}

/* ======================================================================== */
/* Thread-Safe Deque                                                         */
/* ========================================================================= */

struct cobalt_tsdeque {
    cobalt_mutex_t     *mutex;
    cobalt_deque_t     *d;
    cobalt_allocator_t *alloc;
};

cobalt_tsdeque_t *cobalt_tsdeque_create(void)
{
    return cobalt_tsdeque_create_with_allocator(cobalt_allocator_get_system());
}

cobalt_tsdeque_t *cobalt_tsdeque_create_with_allocator(cobalt_allocator_t *alloc)
{
    if (!alloc) {
        return NULL;
    }
    cobalt_mutex_t *mutex = cobalt_mutex_create();
    if (!mutex) {
        return NULL;
    }
    cobalt_tsdeque_t *ts = (cobalt_tsdeque_t *)alloc->alloc(alloc, sizeof(cobalt_tsdeque_t));
    if (!ts) {
        cobalt_mutex_destroy(mutex);
        return NULL;
    }
    ts->d = cobalt_deque_create_with_allocator(alloc);
    if (!ts->d) {
        alloc->free(alloc, ts);
        cobalt_mutex_destroy(mutex);
        return NULL;
    }
    ts->mutex = mutex;
    ts->alloc = alloc;
    return ts;
}

void cobalt_tsdeque_destroy(cobalt_tsdeque_t *d)
{
    if (!d) {
        return;
    }
    cobalt_deque_destroy(d->d);
    cobalt_mutex_destroy(d->mutex);
    d->alloc->free(d->alloc, d);
}

int cobalt_tsdeque_push_front(cobalt_tsdeque_t *d, void *item)
{
    if (!d) {
        return -1;
    }
    cobalt_mutex_lock(d->mutex);
    int ret = cobalt_deque_push_front(d->d, item);
    cobalt_mutex_unlock(d->mutex);
    return ret;
}

int cobalt_tsdeque_push_back(cobalt_tsdeque_t *d, void *item)
{
    if (!d) {
        return -1;
    }
    cobalt_mutex_lock(d->mutex);
    int ret = cobalt_deque_push_back(d->d, item);
    cobalt_mutex_unlock(d->mutex);
    return ret;
}

void *cobalt_tsdeque_pop_front(cobalt_tsdeque_t *d)
{
    if (!d) {
        return NULL;
    }
    cobalt_mutex_lock(d->mutex);
    void *item = cobalt_deque_pop_front(d->d);
    cobalt_mutex_unlock(d->mutex);
    return item;
}

void *cobalt_tsdeque_pop_back(cobalt_tsdeque_t *d)
{
    if (!d) {
        return NULL;
    }
    cobalt_mutex_lock(d->mutex);
    void *item = cobalt_deque_pop_back(d->d);
    cobalt_mutex_unlock(d->mutex);
    return item;
}

void *cobalt_tsdeque_peek_front(const cobalt_tsdeque_t *d)
{
    if (!d) {
        return NULL;
    }
    cobalt_mutex_lock(d->mutex);
    void *item = cobalt_deque_peek_front(d->d);
    cobalt_mutex_unlock(d->mutex);
    return item;
}

void *cobalt_tsdeque_peek_back(const cobalt_tsdeque_t *d)
{
    if (!d) {
        return NULL;
    }
    cobalt_mutex_lock(d->mutex);
    void *item = cobalt_deque_peek_back(d->d);
    cobalt_mutex_unlock(d->mutex);
    return item;
}

size_t cobalt_tsdeque_size(const cobalt_tsdeque_t *d)
{
    if (!d) {
        return 0;
    }
    cobalt_mutex_lock(d->mutex);
    size_t sz = cobalt_deque_size(d->d);
    cobalt_mutex_unlock(d->mutex);
    return sz;
}

int cobalt_tsdeque_is_empty(const cobalt_tsdeque_t *d)
{
    if (!d) {
        return 1;
    }
    cobalt_mutex_lock(d->mutex);
    int empty = cobalt_deque_is_empty(d->d);
    cobalt_mutex_unlock(d->mutex);
    return empty;
}
