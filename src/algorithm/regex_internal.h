/**
 * @file regex_internal.h
 * @brief Private definitions shared by the regex parser, compiler and VM
 */

#ifndef COBALT_ALGORITHM_REGEX_INTERNAL_H
#define COBALT_ALGORITHM_REGEX_INTERNAL_H

#include "cobalt/algorithm/regex.h"
#include "cobalt/memory/allocator.h"
#include "cobalt/runtime/error.h"
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static inline void *re_alloc(cobalt_allocator_t *alloc, size_t size)
{
    return alloc ? alloc->alloc(alloc, size) : malloc(size);
}

static inline void re_free(cobalt_allocator_t *alloc, void *ptr)
{
    if (alloc) {
        alloc->free(alloc, ptr);
    } else {
        free(ptr);
    }
}

static inline void *re_realloc(cobalt_allocator_t *alloc, void *ptr, size_t new_size)
{
    return alloc ? alloc->realloc(alloc, ptr, new_size) : realloc(ptr, new_size);
}

/* -------------------------------------------------------------------------- */
/* Bytecode Instruction Set                                                   */
/* -------------------------------------------------------------------------- */

typedef enum {
    OP_CHAR,
    OP_ANY,
    OP_CLASS,
    OP_BOL,
    OP_EOL,
    OP_WORD_BOUNDARY,
    OP_JUMP,
    OP_SPLIT,
    OP_SAVE,
    OP_BACKREF,
    OP_MATCH
} cobalt_opcode_t;

typedef struct {
    uint8_t opcode;
    uint8_t sub_op; /* slot for OP_SAVE, group_idx for OP_BACKREF, negate for OP_CLASS /
                       OP_WORD_BOUNDARY */
    uint16_t flags; /* flags: bit 0: case-insensitive, bit 1: match_newline */
    union {
        char ch;
        struct {
            uint32_t bitmap[8];
        } cls;
        struct {
            int32_t target;
        } jump;
        struct {
            int32_t target1;
            int32_t target2;
        } split;
    } u;
} cobalt_regex_inst_t;

struct cobalt_regex {
    cobalt_regex_inst_t *insts;
    size_t               inst_count;
    size_t               inst_capacity;
    size_t               capture_count;
    int                  flags;
    cobalt_allocator_t  *alloc;
    uint32_t             exact_pc;
    uint32_t             search_pc;
};

/* -------------------------------------------------------------------------- */
/* 256-Bit Character Class Bitmap Operations                                  */
/* -------------------------------------------------------------------------- */
/* AST Data Structures & Node Pool                                            */
/* -------------------------------------------------------------------------- */

#define AST_NULL UINT32_MAX

typedef enum {
    AST_EMPTY,
    AST_CHAR,
    AST_ANY,
    AST_CLASS,
    AST_BOL,
    AST_EOL,
    AST_WORD_BOUNDARY,
    AST_CONCAT,
    AST_ALT,
    AST_QUANT,
    AST_GROUP,
    AST_BACKREF
} ast_type_t;

typedef struct {
    ast_type_t type;
    uint32_t   left;
    uint32_t   right;
    int32_t    min_reps;
    int32_t    max_reps; /* -1 for unbounded */
    bool       greedy;
    bool       negate;
    uint8_t    group_idx;
    char       ch;
    uint32_t   bitmap[8];
} ast_node_t;

typedef struct {
    ast_node_t         *nodes;
    size_t              count;
    size_t              capacity;
    cobalt_allocator_t *alloc;
    bool                oom;
} node_pool_t;
static inline bool cobalt_regex_node_pool_init(node_pool_t *pool, cobalt_allocator_t *alloc)
{
    pool->alloc    = alloc;
    pool->count    = 0;
    pool->capacity = 64;
    pool->oom      = false;
    pool->nodes    = (ast_node_t *)re_alloc(alloc, pool->capacity * sizeof(ast_node_t));
    if (!pool->nodes) {
        pool->oom = true;
        return false;
    }
    return true;
}

static inline void cobalt_regex_node_pool_destroy(node_pool_t *pool)
{
    if (pool->nodes) {
        re_free(pool->alloc, pool->nodes);
        pool->nodes = NULL;
    }
    pool->count    = 0;
    pool->capacity = 0;
}

uint32_t cobalt_regex_parse(const char     *pattern,
                            int             flags,
                            node_pool_t    *pool,
                            cobalt_error_t *out_error,
                            size_t         *out_group_count);

#endif /* COBALT_ALGORITHM_REGEX_INTERNAL_H */
