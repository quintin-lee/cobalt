/**
 * @file lfhashmap_internal.h
 * @brief Private types and helpers for the lock-free hashmap and its iterator
 */

#ifndef COBALT_CONTAINER_LFHASHMAP_INTERNAL_H
#define COBALT_CONTAINER_LFHASHMAP_INTERNAL_H

#include "cobalt/container/lfhashmap.h"
#include "cobalt/runtime/error.h"
#include <stdalign.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define COBALT_LFHASHMAP_MAX_SEGMENTS 32
#define COBALT_LFHASHMAP_INIT_BUCKETS 4
#define COBALT_LFHASHMAP_MAX_LOAD 0.75

#define SO_REGULAR_BIT ((uint64_t)1 << 63)

/**
 * @brief Internal node structure for the split-ordered list
 */
typedef struct cobalt_lfhashmap_node {
    uint64_t           so_key; /* Bit-reversed split-order key */
    void              *key;    /* User key pointer (NULL for dummy nodes) */
    _Atomic(void *)    value;  /* User value pointer (NULL for dummy nodes) */
    _Atomic(uintptr_t) next;   /* Next node pointer tagged with bit-0 mark */
} cobalt_lfhashmap_node_t;

/**
 * @brief Main lock-free hashmap control structure
 */
struct cobalt_lfhashmap {
    /* Top-level directory of 32 segments */
    _Atomic(cobalt_lfhashmap_node_t **) segments[COBALT_LFHASHMAP_MAX_SEGMENTS];

    atomic_size_t count;        /* Number of active regular elements */
    atomic_size_t bucket_count; /* Current logical bucket capacity (power of 2) */

    cobalt_lfhash_func_t  hash_func;     /* Hash function callback */
    cobalt_lfequal_func_t equal_func;    /* Equality comparison callback */
    bool                  fast_ptr_mode; /* True for inline pointer/integer key mode */

    cobalt_allocator_t *allocator; /* Injectable memory allocator */
    cobalt_ebr_t       *ebr;       /* Epoch-Based Reclamation engine */
    bool                owns_ebr;  /* True if EBR engine was created internally */
};

/**
 * @brief Concurrent safe iterator holding pinned EBR epoch
 */
struct cobalt_lfhashmap_iter {
    cobalt_lfhashmap_t      *map;
    cobalt_ebr_handle_t     *handle;
    cobalt_lfhashmap_node_t *curr;
    bool                     finished;
};

typedef struct {
    uint64_t             ebr_id;
    cobalt_ebr_handle_t *handle;
} tls_ebr_cache_t;

/* -------------------------------------------------------------------------- */
/* Memory Allocator Wrappers                                                  */

static inline void *sl_alloc(cobalt_lfhashmap_t *map, size_t size)
{
    if (map && map->allocator && map->allocator->alloc) {
        return map->allocator->alloc(map->allocator, size);
    }
    return malloc(size);
}

static inline void sl_free(cobalt_lfhashmap_t *map, void *ptr)
{
    if (!ptr) {
        return;
    }
    if (map && map->allocator && map->allocator->free) {
        map->allocator->free(map->allocator, ptr);
    } else {
        free(ptr);
    }
}

static inline bool is_regular_node(uint64_t so_key)
{
    return (so_key & 1ULL) != 0;
}

cobalt_ebr_handle_t *cobalt_lfhashmap_internal_get_tls_ebr_handle(cobalt_lfhashmap_t *map);

#endif /* COBALT_CONTAINER_LFHASHMAP_INTERNAL_H */
