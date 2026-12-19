/**
 * @file lfhashmap_iter.c
 * @brief Introspection and iterator API for the lock-free hashmap
 */

#include "lfhashmap_internal.h"

cobalt_lfhashmap_iter_t *cobalt_lfhashmap_iter_create(cobalt_lfhashmap_t *map)
{
    if (!map) {
        return NULL;
    }

    cobalt_lfhashmap_iter_t *iter =
        (cobalt_lfhashmap_iter_t *)sl_alloc(map, sizeof(cobalt_lfhashmap_iter_t));
    if (!iter) {
        return NULL;
    }

    iter->map      = map;
    iter->handle   = cobalt_lfhashmap_internal_get_tls_ebr_handle(map);
    iter->finished = false;

    cobalt_ebr_enter(iter->handle);

    cobalt_lfhashmap_node_t **seg0 = atomic_load_explicit(&map->segments[0], memory_order_acquire);
    iter->curr                     = seg0 ? seg0[0] : NULL;

    return iter;
}

bool cobalt_lfhashmap_iter_next(cobalt_lfhashmap_iter_t *iter, void **out_key, void **out_value)
{
    if (!iter || iter->finished) {
        return false;
    }

    while (iter->curr != NULL) {
        cobalt_lfhashmap_node_t *n           = iter->curr;
        uintptr_t                next_tagged = atomic_load_explicit(&n->next, memory_order_acquire);
        iter->curr = (cobalt_lfhashmap_node_t *)COBALT_GET_UNMARKED(next_tagged);

        /* Skip marked (logically deleted) nodes */
        if (COBALT_IS_MARKED(next_tagged)) {
            continue;
        }

        /* Skip dummy sentinel nodes (LSB == 0) */
        if (!is_regular_node(n->so_key)) {
            continue;
        }

        if (out_key) {
            *out_key = n->key;
        }
        if (out_value) {
            *out_value = atomic_load_explicit(&n->value, memory_order_acquire);
        }
        return true;
    }

    iter->finished = true;
    return false;
}

void cobalt_lfhashmap_iter_destroy(cobalt_lfhashmap_iter_t *iter)
{
    if (!iter) {
        return;
    }
    cobalt_ebr_exit(iter->handle);
    sl_free(iter->map, iter);
}
