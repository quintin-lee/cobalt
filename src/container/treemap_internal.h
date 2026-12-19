/**
 * @file treemap_internal.h
 * @brief Private red-black tree types shared by treemap implementation files
 */

#ifndef COBALT_CONTAINER_TREEMAP_INTERNAL_H
#define COBALT_CONTAINER_TREEMAP_INTERNAL_H

#include "cobalt/container/treemap.h"
#include "cobalt/interface/map.h"
#include "cobalt/memory/allocator.h"
#include "cobalt/runtime/error.h"
#include "cobalt/utils/string.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RB_RED 0
#define RB_BLACK 1

/**
 * @brief Red-black tree node holding one key-value entry
 */
typedef struct treemap_node {
    void                *key;       /**< Key pointer (owned copy when key_owned) */
    void                *value;     /**< Value pointer stored */
    struct treemap_node *left;      /**< Left child */
    struct treemap_node *right;     /**< Right child */
    struct treemap_node *parent;    /**< Parent node (NULL for root) */
    int                  color;     /**< RB_RED or RB_BLACK */
    int                  key_owned; /**< Non-zero when key memory is owned */
} treemap_node_t;

/**
 * @brief Internal treemap state shared by all operations
 */
typedef struct {
    treemap_node_t       *root; /**< Root of the red-black tree */
    size_t                size; /**< Number of entries stored */
    cobalt_allocator_t   *alloc;
    cobalt_compare_func_t compare_func; /**< Key ordering function */
} treemap_impl_t;

/**
 * @brief Opaque treemap structure
 * @details Embeds cobalt_map_t as first member for map polymorphism.
 */
struct cobalt_treemap {
    cobalt_map_t   base; /**< Map interface (polymorphic base) */
    treemap_impl_t impl;
};

treemap_node_t      *
cobalt_treemap_rb_find(treemap_node_t *node, const void *key, const treemap_impl_t *impl);
void cobalt_treemap_rb_destroy_tree(treemap_impl_t *impl, treemap_node_t *node);

extern const cobalt_map_t cobalt_treemap_map_vtable;

#endif /* COBALT_CONTAINER_TREEMAP_INTERNAL_H */
