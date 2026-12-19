/**
 * @file treemap_map.c
 * @brief Map interface adapter and sorted iterator for TreeMap
 */

#include "treemap_internal.h"

/* ========================================================================= */
/* In-order iterator (sorted by key)                                         */
/* ========================================================================= */

/**
 * @brief Iterator state for in-order key-sorted traversal
 */
typedef struct {
    treemap_impl_t     *impl;      /**< Backing tree state */
    treemap_node_t    **stack;     /**< Ancestor stack for traversal */
    size_t              stack_top; /**< Depth of the traversal stack */
    size_t              stack_cap; /**< Allocated stack capacity */
    int                 finished;  /**< Non-zero once traversal is exhausted */
    cobalt_allocator_t *alloc;
} treemap_map_iter_t;

/**
 * @brief push node onto iterator traversal stack growing it as needed
 * @param iter iterator holding stack
 * @param node node to push
 * @note marks iterator finished when stack growth fails
 */
static void stack_push(treemap_map_iter_t *iter, treemap_node_t *node)
{
    if (iter->stack_top == iter->stack_cap) {
        size_t max_cap = SIZE_MAX / sizeof(treemap_node_t *);
        size_t new_cap;
        if (iter->stack_cap == 0) {
            new_cap = 16;
        } else if (iter->stack_cap > max_cap / 2) {
            new_cap = max_cap; /* capped: retry same size; OOM -> finished */
        } else {
            new_cap = iter->stack_cap * 2;
        }
        treemap_node_t **ns = (treemap_node_t **)iter->alloc->realloc(
            iter->alloc, iter->stack, new_cap * sizeof(treemap_node_t *));
        if (!ns) {
            iter->finished = 1;
            return;
        }
        iter->stack     = ns;
        iter->stack_cap = new_cap;
    }
    iter->stack[iter->stack_top++] = node;
}

/**
 * @brief report whether iterator has remaining pairs
 * @param ctx iterator state
 * @return nonzero while pairs remain
 */
static int treemap_map_iter_has_next(void *ctx)
{
    treemap_map_iter_t *iter = (treemap_map_iter_t *)ctx;
    return !iter->finished;
}

/**
 * @brief yield next key-value pair in sorted key order
 * @param ctx iterator state
 * @return next pair, or empty pair when exhausted
 */
static cobalt_map_pair_t treemap_map_iter_next(void *ctx)
{
    treemap_map_iter_t *iter = (treemap_map_iter_t *)ctx;
    cobalt_map_pair_t   pair = {NULL, NULL};

    if (iter->finished) {
        return pair;
    }

    if (iter->stack_top == 0) {
        treemap_node_t *cur = iter->impl->root;
        while (cur) {
            stack_push(iter, cur);
            cur = cur->left;
        }
    }

    if (iter->stack_top == 0) {
        iter->finished = 1;
        return pair;
    }

    treemap_node_t *node = iter->stack[--iter->stack_top];
    pair.key             = node->key;
    pair.value           = node->value;

    if (node->right) {
        treemap_node_t *cur = node->right;
        while (cur) {
            stack_push(iter, cur);
            cur = cur->left;
        }
    } else if (iter->stack_top == 0) {
        iter->finished = 1;
    }

    return pair;
}

/**
 * @brief release iterator stack and state
 * @param ctx iterator state to destroy
 */
static void treemap_map_iter_destroy(void *ctx)
{
    if (ctx) {
        treemap_map_iter_t *iter = (treemap_map_iter_t *)ctx;
        iter->alloc->free(iter->alloc, iter->stack);
        iter->alloc->free(iter->alloc, iter);
    }
}

static const cobalt_map_iterator_vtable_t treemap_map_iter_vtable = {
    .has_next = treemap_map_iter_has_next,
    .next     = treemap_map_iter_next,
    .destroy  = treemap_map_iter_destroy,
};

/**
 * @brief create in-order iterator over map entries
 * @param self map interface pointer
 * @return new iterator, or NULL on allocation failure
 */
static cobalt_map_iterator_t *treemap_map_iterator(cobalt_map_t *self)
{
    cobalt_treemap_t *map = (cobalt_treemap_t *)self;

    treemap_map_iter_t *iter_state =
        (treemap_map_iter_t *)map->impl.alloc->alloc(map->impl.alloc, sizeof(treemap_map_iter_t));
    if (iter_state) {
        memset(iter_state, 0, sizeof(treemap_map_iter_t));
        iter_state->impl      = &map->impl;
        iter_state->stack     = NULL;
        iter_state->stack_top = 0;
        iter_state->stack_cap = 0;
        iter_state->finished  = 0;
        iter_state->alloc     = map->impl.alloc;
    }
    if (!iter_state) {
        return NULL;
    }
    cobalt_map_iterator_t *iter = (cobalt_map_iterator_t *)map->impl.alloc->alloc(
        map->impl.alloc, sizeof(cobalt_map_iterator_t));
    if (!iter) {
        map->impl.alloc->free(map->impl.alloc, iter_state);
        return NULL;
    }
    iter->vtable = &treemap_map_iter_vtable;
    iter->data   = iter_state;
    iter->alloc  = map->impl.alloc;
    return iter;
}

/* ========================================================================= */
/* Map interface functions                                                  */
/* ========================================================================= */

/**
 * @brief look up value through map interface slot
 * @param self map interface pointer
 * @param key key pointer
 * @param key_len unused key length
 * @return value pointer, or NULL when absent
 */
static void *treemap_map_get(cobalt_map_t *self, const void *key, size_t key_len)
{
    (void)key_len;
    cobalt_treemap_t *map = (cobalt_treemap_t *)self;
    return cobalt_treemap_get(map, (const char *)key);
}

/**
 * @brief insert value through map interface slot
 * @param self map interface pointer
 * @param key key pointer
 * @param key_len unused key length
 * @param value value pointer to store
 * @return 0 on success, -1 on failure
 */
static int treemap_map_put(cobalt_map_t *self, const void *key, size_t key_len, void *value)
{
    (void)key_len;
    cobalt_treemap_t *map = (cobalt_treemap_t *)self;
    return cobalt_treemap_put(map, (const char *)key, value);
}

/**
 * @brief remove entry through map interface slot
 * @param self map interface pointer
 * @param key key pointer
 * @param key_len unused key length
 * @return 0 on success, -1 when key absent
 */
static int treemap_map_remove(cobalt_map_t *self, const void *key, size_t key_len)
{
    (void)key_len;
    cobalt_treemap_t *map = (cobalt_treemap_t *)self;
    return cobalt_treemap_remove(map, (const char *)key);
}

/**
 * @brief report entry count through map interface slot
 * @param self map interface pointer
 * @return number of entries
 */
static size_t treemap_map_size(cobalt_map_t *self)
{
    cobalt_treemap_t *map = (cobalt_treemap_t *)self;
    return cobalt_treemap_size(map);
}

/**
 * @brief report emptiness through map interface slot
 * @param self map interface pointer
 * @return nonzero when map holds no entries
 */
static int treemap_map_is_empty(cobalt_map_t *self)
{
    cobalt_treemap_t *map = (cobalt_treemap_t *)self;
    return cobalt_treemap_size(map) == 0;
}

/**
 * @brief destroy map through map interface slot
 * @param self map interface pointer
 */
static void treemap_map_destroy(cobalt_map_t *self)
{
    cobalt_treemap_t *map = (cobalt_treemap_t *)self;
    cobalt_treemap_destroy(map);
}

/**
 * @brief test key presence through map interface slot
 * @param self map interface pointer
 * @param key key pointer
 * @param key_len unused key length
 * @return nonzero when key exists
 */
static int treemap_map_contains(cobalt_map_t *self, const void *key, size_t key_len)
{
    (void)key_len;
    cobalt_treemap_t *map = (cobalt_treemap_t *)self;
    return cobalt_treemap_rb_find(map->impl.root, key, &map->impl) != NULL;
}

/**
 * @brief remove all entries through map interface slot
 * @param self map interface pointer
 */
static void treemap_map_clear(cobalt_map_t *self)
{
    cobalt_treemap_t *map = (cobalt_treemap_t *)self;
    if (map->impl.root) {
        cobalt_treemap_rb_destroy_tree(&map->impl, map->impl.root);
        map->impl.root = NULL;
    }
    map->impl.size = 0;
}

const cobalt_map_t cobalt_treemap_map_vtable = {
    .get      = treemap_map_get,
    .put      = treemap_map_put,
    .remove   = treemap_map_remove,
    .contains = treemap_map_contains,
    .clear    = treemap_map_clear,
    .size     = treemap_map_size,
    .is_empty = treemap_map_is_empty,
    .iterator = treemap_map_iterator,
    .destroy  = treemap_map_destroy,
};

/* ========================================================================= */
/* Public iterator factory                                                    */
/* ========================================================================= */

/// @brief Create a map iterator for this tree map
/// @param map Tree map instance
/// @return Iterator pointer, or NULL on failure
/// @note Returns a cobalt_map_iterator_t compatible with the Map interface.
///       Destroy with cobalt_map_iterator_destroy().
cobalt_map_iterator_t *cobalt_treemap_iterator_create(cobalt_treemap_t *map)
{
    if (!map) {
        return NULL;
    }
    return treemap_map_iterator((cobalt_map_t *)map);
}
