/**
 * @file regex.c
 * @brief Regular expression bytecode compiler and public lifecycle API
 */

#include "regex_internal.h"

/* -------------------------------------------------------------------------- */
/* Bytecode Instruction Generator                                             */
/* -------------------------------------------------------------------------- */

typedef struct {
    cobalt_regex_inst_t *insts;
    size_t               count;
    size_t               capacity;
    cobalt_allocator_t  *alloc;
    bool                 oom;
} codegen_t;

static uint32_t emit_inst(codegen_t *cg, cobalt_opcode_t op)
{
    if (cg->oom) {
        return 0;
    }
    if (cg->count >= cg->capacity) {
        size_t max_cap = SIZE_MAX / sizeof(cobalt_regex_inst_t);
        size_t new_cap =
            cg->capacity == 0 ? 32 : (cg->capacity > max_cap / 2 ? max_cap : cg->capacity * 2);
        cobalt_regex_inst_t *new_insts = (cobalt_regex_inst_t *)re_realloc(
            cg->alloc, cg->insts, new_cap * sizeof(cobalt_regex_inst_t));
        if (!new_insts) {
            cg->oom = true;
            return 0;
        }
        cg->insts    = new_insts;
        cg->capacity = new_cap;
    }
    uint32_t idx = (uint32_t)cg->count++;
    memset(&cg->insts[idx], 0, sizeof(cobalt_regex_inst_t));
    cg->insts[idx].opcode = (uint8_t)op;
    return idx;
}

static void compile_node(codegen_t *cg, const node_pool_t *pool, uint32_t node_idx, int flags)
{
    if (node_idx == AST_NULL || cg->oom) {
        return;
    }
    const ast_node_t *node = &pool->nodes[node_idx];

    switch (node->type) {
    case AST_EMPTY:
        break;

    case AST_CHAR: {
        uint32_t pc        = emit_inst(cg, OP_CHAR);
        cg->insts[pc].u.ch = node->ch;
        if (flags & COBALT_REGEX_CASE_INSENSITIVE) {
            cg->insts[pc].flags |= 1U;
        }
        break;
    }

    case AST_ANY: {
        uint32_t pc = emit_inst(cg, OP_ANY);
        if (flags & COBALT_REGEX_DOTALL) {
            cg->insts[pc].flags |= 1U;
        }
        break;
    }

    case AST_CLASS: {
        uint32_t pc          = emit_inst(cg, OP_CLASS);
        cg->insts[pc].sub_op = node->negate ? 1 : 0;
        memcpy(cg->insts[pc].u.cls.bitmap, node->bitmap, sizeof(node->bitmap));
        break;
    }

    case AST_BOL:
        emit_inst(cg, OP_BOL);
        break;

    case AST_EOL:
        emit_inst(cg, OP_EOL);
        break;

    case AST_WORD_BOUNDARY: {
        uint32_t pc          = emit_inst(cg, OP_WORD_BOUNDARY);
        cg->insts[pc].sub_op = node->negate ? 1 : 0;
        break;
    }

    case AST_BACKREF: {
        uint32_t pc          = emit_inst(cg, OP_BACKREF);
        cg->insts[pc].sub_op = node->group_idx;
        if (flags & COBALT_REGEX_CASE_INSENSITIVE) {
            cg->insts[pc].flags |= 1U;
        }
        break;
    }

    case AST_GROUP: {
        uint32_t s1          = emit_inst(cg, OP_SAVE);
        cg->insts[s1].sub_op = (uint8_t)(2 * node->group_idx);

        compile_node(cg, pool, node->left, flags);

        uint32_t s2          = emit_inst(cg, OP_SAVE);
        cg->insts[s2].sub_op = (uint8_t)(2 * node->group_idx + 1);
        break;
    }

    case AST_CONCAT:
        compile_node(cg, pool, node->left, flags);
        compile_node(cg, pool, node->right, flags);
        break;

    case AST_ALT: {
        uint32_t split_pc = emit_inst(cg, OP_SPLIT);
        uint32_t body_a   = (uint32_t)cg->count;
        compile_node(cg, pool, node->left, flags);
        uint32_t jump_pc = emit_inst(cg, OP_JUMP);
        uint32_t body_b  = (uint32_t)cg->count;
        compile_node(cg, pool, node->right, flags);
        uint32_t end_pc = (uint32_t)cg->count;

        cg->insts[split_pc].u.split.target1 = (int32_t)body_a;
        cg->insts[split_pc].u.split.target2 = (int32_t)body_b;
        cg->insts[jump_pc].u.jump.target    = (int32_t)end_pc;
        break;
    }

    case AST_QUANT: {
        int32_t min_r  = node->min_reps;
        int32_t max_r  = node->max_reps;
        bool    greedy = node->greedy;

        if (min_r == 0 && max_r == 1) {
            uint32_t split_pc = emit_inst(cg, OP_SPLIT);
            uint32_t body_pc  = (uint32_t)cg->count;
            compile_node(cg, pool, node->left, flags);
            uint32_t end_pc = (uint32_t)cg->count;

            if (greedy) {
                cg->insts[split_pc].u.split.target1 = (int32_t)body_pc;
                cg->insts[split_pc].u.split.target2 = (int32_t)end_pc;
            } else {
                cg->insts[split_pc].u.split.target1 = (int32_t)end_pc;
                cg->insts[split_pc].u.split.target2 = (int32_t)body_pc;
            }
        } else if (min_r == 0 && max_r == -1) {
            uint32_t start_pc = (uint32_t)cg->count;
            uint32_t split_pc = emit_inst(cg, OP_SPLIT);
            uint32_t body_pc  = (uint32_t)cg->count;
            compile_node(cg, pool, node->left, flags);
            uint32_t jump_pc                 = emit_inst(cg, OP_JUMP);
            cg->insts[jump_pc].u.jump.target = (int32_t)start_pc;
            uint32_t end_pc                  = (uint32_t)cg->count;

            if (greedy) {
                cg->insts[split_pc].u.split.target1 = (int32_t)body_pc;
                cg->insts[split_pc].u.split.target2 = (int32_t)end_pc;
            } else {
                cg->insts[split_pc].u.split.target1 = (int32_t)end_pc;
                cg->insts[split_pc].u.split.target2 = (int32_t)body_pc;
            }
        } else if (min_r == 1 && max_r == -1) {
            uint32_t start_pc = (uint32_t)cg->count;
            compile_node(cg, pool, node->left, flags);
            uint32_t split_pc = emit_inst(cg, OP_SPLIT);
            uint32_t end_pc   = (uint32_t)cg->count;

            if (greedy) {
                cg->insts[split_pc].u.split.target1 = (int32_t)start_pc;
                cg->insts[split_pc].u.split.target2 = (int32_t)end_pc;
            } else {
                cg->insts[split_pc].u.split.target1 = (int32_t)end_pc;
                cg->insts[split_pc].u.split.target2 = (int32_t)start_pc;
            }
        } else {
            for (int32_t i = 0; i < min_r; i++) {
                compile_node(cg, pool, node->left, flags);
            }
            if (max_r == -1) {
                uint32_t start_pc = (uint32_t)cg->count;
                uint32_t split_pc = emit_inst(cg, OP_SPLIT);
                uint32_t body_pc  = (uint32_t)cg->count;
                compile_node(cg, pool, node->left, flags);
                uint32_t jump_pc                 = emit_inst(cg, OP_JUMP);
                cg->insts[jump_pc].u.jump.target = (int32_t)start_pc;
                uint32_t end_pc                  = (uint32_t)cg->count;

                if (greedy) {
                    cg->insts[split_pc].u.split.target1 = (int32_t)body_pc;
                    cg->insts[split_pc].u.split.target2 = (int32_t)end_pc;
                } else {
                    cg->insts[split_pc].u.split.target1 = (int32_t)end_pc;
                    cg->insts[split_pc].u.split.target2 = (int32_t)body_pc;
                }
            } else if (max_r > min_r) {
                int32_t  opt_count = max_r - min_r;
                uint32_t split_pcs[128];
                for (int32_t i = 0; i < opt_count; i++) {
                    split_pcs[i]     = emit_inst(cg, OP_SPLIT);
                    uint32_t body_pc = (uint32_t)cg->count;
                    compile_node(cg, pool, node->left, flags);
                    if (greedy) {
                        cg->insts[split_pcs[i]].u.split.target1 = (int32_t)body_pc;
                    } else {
                        cg->insts[split_pcs[i]].u.split.target2 = (int32_t)body_pc;
                    }
                }
                uint32_t end_pc = (uint32_t)cg->count;
                for (int32_t i = 0; i < opt_count; i++) {
                    if (greedy) {
                        cg->insts[split_pcs[i]].u.split.target2 = (int32_t)end_pc;
                    } else {
                        cg->insts[split_pcs[i]].u.split.target1 = (int32_t)end_pc;
                    }
                }
            }
        }
        break;
    }
    }
}

static bool ast_is_anchored_start(const node_pool_t *pool, uint32_t node_idx)
{
    if (node_idx == AST_NULL) {
        return false;
    }
    const ast_node_t *node = &pool->nodes[node_idx];
    if (node->type == AST_BOL) {
        return true;
    }
    if (node->type == AST_CONCAT) {
        return ast_is_anchored_start(pool, node->left);
    }
    if (node->type == AST_GROUP) {
        return ast_is_anchored_start(pool, node->left);
    }
    return false;
}

/* -------------------------------------------------------------------------- */
/* Public API Implementation                                                  */
/* -------------------------------------------------------------------------- */

cobalt_regex_t *cobalt_regex_compile(const char *pattern, int flags)
{
    return cobalt_regex_compile_with_alloc(pattern, flags, NULL);
}

cobalt_regex_t *
cobalt_regex_compile_with_alloc(const char *pattern, int flags, cobalt_allocator_t *alloc)
{
    if (!pattern) {
        cobalt_error_set(NULL, COBALT_ERROR_INVALID_ARGUMENT);
        return NULL;
    }

    node_pool_t pool;
    if (!cobalt_regex_node_pool_init(&pool, alloc)) {
        cobalt_error_set(NULL, COBALT_ERROR_OUT_OF_MEMORY);
        return NULL;
    }

    cobalt_error_t parse_error = COBALT_SUCCESS;
    size_t         group_count = 0;
    uint32_t       root = cobalt_regex_parse(pattern, flags, &pool, &parse_error, &group_count);

    if (parse_error != COBALT_SUCCESS) {
        cobalt_error_set(NULL,
                         pool.oom ? COBALT_ERROR_OUT_OF_MEMORY : COBALT_ERROR_INVALID_ARGUMENT);
        cobalt_regex_node_pool_destroy(&pool);
        return NULL;
    }

    codegen_t cg;
    cg.insts    = NULL;
    cg.count    = 0;
    cg.capacity = 0;
    cg.alloc    = alloc;
    cg.oom      = false;

    bool     anchored  = ast_is_anchored_start(&pool, root) && !(flags & COBALT_REGEX_MULTILINE);
    uint32_t search_pc = 0;
    uint32_t exact_pc  = 0;

    if (!anchored) {
        /* Unanchored search prefix:
         * 0: OP_SPLIT exact_pc, 1
         * 1: OP_ANY (flags |= 1 for match newline)
         * 2: OP_JUMP 0
         */
        uint32_t s_pc   = emit_inst(&cg, OP_SPLIT);
        uint32_t any_pc = emit_inst(&cg, OP_ANY);
        cg.insts[any_pc].flags |= 1U; /* match newline */
        uint32_t j_pc                  = emit_inst(&cg, OP_JUMP);
        cg.insts[j_pc].u.jump.target   = 0;
        exact_pc                       = (uint32_t)cg.count;
        cg.insts[s_pc].u.split.target1 = (int32_t)exact_pc;
        cg.insts[s_pc].u.split.target2 = (int32_t)any_pc;
        search_pc                      = 0;
    } else {
        search_pc = 0;
        exact_pc  = 0;
    }

    /* Emit save 0 (start of whole match) */
    uint32_t save0         = emit_inst(&cg, OP_SAVE);
    cg.insts[save0].sub_op = 0;

    /* Compile root AST */
    compile_node(&cg, &pool, root, flags);

    /* Emit save 1 (end of whole match) */
    uint32_t save1         = emit_inst(&cg, OP_SAVE);
    cg.insts[save1].sub_op = 1;

    /* Emit match terminator */
    emit_inst(&cg, OP_MATCH);

    cobalt_regex_node_pool_destroy(&pool);

    if (cg.oom) {
        if (cg.insts) {
            re_free(alloc, cg.insts);
        }
        cobalt_error_set(NULL, COBALT_ERROR_OUT_OF_MEMORY);
        return NULL;
    }

    cobalt_regex_t *re = (cobalt_regex_t *)re_alloc(alloc, sizeof(cobalt_regex_t));
    if (!re) {
        if (cg.insts) {
            re_free(alloc, cg.insts);
        }
        cobalt_error_set(NULL, COBALT_ERROR_OUT_OF_MEMORY);
        return NULL;
    }

    re->insts         = cg.insts;
    re->inst_count    = cg.count;
    re->inst_capacity = cg.capacity;
    re->capture_count = group_count;
    re->flags         = flags;
    re->alloc         = alloc;
    re->exact_pc      = exact_pc;
    re->search_pc     = search_pc;

    return re;
}

void cobalt_regex_destroy(cobalt_regex_t *re)
{
    if (!re) {
        return;
    }
    if (re->insts) {
        re_free(re->alloc, re->insts);
        re->insts = NULL;
    }
    re_free(re->alloc, re);
}

size_t cobalt_regex_capture_count(const cobalt_regex_t *re)
{
    return re ? re->capture_count : 0;
}
