/**
 * @file checking_allocator.h
 * @brief Hardened debug allocator with canaries and lifetime tracking
 *
 * The checking allocator wraps the system allocator and is fully compatible
 * with cobalt_allocator_t (its vtable is the first member), so it can be
 * injected into any container or object. It detects:
 *  - out-of-bounds writes (front/back canaries),
 *  - double frees and frees of foreign pointers (live-block registry),
 *  - damaged allocation headers (magic),
 *  - leaks remaining at destroy time (report + optional abort).
 *
 * Freed user bytes are poisoned with 0xDD to make stale-pointer reads more
 * likely to fail loudly. True use-after-free detection still requires ASan.
 *
 * By default a violation prints to stderr and aborts for corruption types;
 * leaks are reported without aborting. Install a handler with
 * cobalt_checking_allocator_set_violation_handler() to observe violations
 * without aborting (useful in tests).
 */
#ifndef COBALT_MEMORY_CHECKING_ALLOCATOR_H
#define COBALT_MEMORY_CHECKING_ALLOCATOR_H

#include "cobalt/memory/allocator.h"

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Categories of violation detected by the checking allocator. */
typedef enum {
    COBALT_CHECKING_DOUBLE_FREE = 0, /**< Pointer already freed / not in registry */
    COBALT_CHECKING_FOREIGN_POINTER, /**< Pointer was not allocated by this allocator */
    COBALT_CHECKING_BAD_CANARY,      /**< Front/back guard bytes were modified */
    COBALT_CHECKING_BAD_MAGIC,       /**< Allocation header was overwritten */
    COBALT_CHECKING_LEAK,            /**< Live block remained at destroy time */
} cobalt_checking_violation_t;

typedef void (*cobalt_checking_violation_handler_t)(cobalt_checking_violation_t violation,
                                                    const char                 *msg,
                                                    void                       *user_data);

/** Opaque checking allocator handle. */
typedef struct cobalt_checking_allocator cobalt_checking_allocator_t;

/** Create an empty checking allocator, or NULL on failure. */
cobalt_checking_allocator_t *cobalt_checking_allocator_create(void);

/**
 * Destroy the allocator. All remaining live blocks are reported as leaks and
 * released. The allocator must have no live references from containers.
 */
void cobalt_checking_allocator_destroy(cobalt_checking_allocator_t *alloc);

/** Return the cobalt_allocator_t vtable pointer for injection. */
cobalt_allocator_t *cobalt_checking_allocator_base(cobalt_checking_allocator_t *alloc);

/** Install (or clear with NULL) a violation handler. */
void cobalt_checking_allocator_set_violation_handler(cobalt_checking_allocator_t        *alloc,
                                                     cobalt_checking_violation_handler_t handler,
                                                     void                               *user_data);

/** Number of blocks currently live. */
size_t cobalt_checking_allocator_live_blocks(const cobalt_checking_allocator_t *alloc);

/** Number of violations recorded since creation. */
size_t cobalt_checking_allocator_violation_count(const cobalt_checking_allocator_t *alloc);

/** Print a report of live blocks to out; returns the number of blocks listed. */
size_t cobalt_checking_allocator_report(const cobalt_checking_allocator_t *alloc, FILE *out);

#ifdef __cplusplus
}
#endif

#endif /* COBALT_MEMORY_CHECKING_ALLOCATOR_H */
