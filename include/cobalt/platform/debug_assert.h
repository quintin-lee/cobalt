/**
 * @file debug_assert.h
 * @brief Debug assertion and runtime diagnostic macros
 *
 * Two levels of checking are provided:
 *  - COBALT_ASSERT: internal invariant that must never fail in correct code.
 *    In Debug builds a failure reports through cobalt_debug_report() and aborts.
 *  - COBALT_CHECK: user-visible precondition (bounds, null pointer, overflow).
 *    In Debug builds a failure only reports a diagnostic; control flow and the
 *    function's return value are unchanged. In Release builds it compiles to
 *    nothing, so hot paths stay allocation-free and branch-free.
 *
 * Diagnostics are dispatched through a process-wide handler which defaults to
 * stderr. Tests (and applications) can install their own handler with
 * cobalt_debug_set_handler().
 */
#ifndef COBALT_DEBUG_ASSERT_H
#define COBALT_DEBUG_ASSERT_H

#include <stdio.h>
#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Kinds of runtime diagnostic emitted by the framework. */
typedef enum {
    COBALT_DEBUG_ASSERTION = 0,    /**< Internal invariant violation */
    COBALT_DEBUG_BOUNDS,           /**< Index outside a valid range */
    COBALT_DEBUG_INVALID_ARG,      /**< Invalid argument passed to an API */
    COBALT_DEBUG_ALLOC_CORRUPTION, /**< Allocation metadata/canary damaged */
    COBALT_DEBUG_LEAK,             /**< Resource not released before destroy */
} cobalt_debug_event_t;

/**
 * Diagnostic handler.
 * @param event   Event category
 * @param file    Source file of the check
 * @param line    Source line of the check
 * @param expr    Stringified expression that failed
 * @param msg     Optional human-readable message (may be NULL)
 * @param user_data Value passed to cobalt_debug_set_handler()
 */
typedef void (*cobalt_debug_handler_t)(cobalt_debug_event_t event,
                                       const char          *file,
                                       int                  line,
                                       const char          *expr,
                                       const char          *msg,
                                       void                *user_data);

/**
 * Install a diagnostic handler. Passing NULL restores the default stderr
 * handler. The handler must not be NULL-free reentrant into the check that
 * invoked it; it should be small and non-blocking.
 */
void cobalt_debug_set_handler(cobalt_debug_handler_t handler, void *user_data);

/** Emit a diagnostic through the currently installed handler. */
void cobalt_debug_report(
    cobalt_debug_event_t event, const char *file, int line, const char *expr, const char *msg);

#ifdef COBALT_DEBUG
/** Internal invariant: report and abort when it does not hold. */
#define COBALT_ASSERT(expr)                                                                        \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            cobalt_debug_report(COBALT_DEBUG_ASSERTION, __FILE__, __LINE__, #expr, NULL);          \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

/** Non-aborting diagnostic for a failed user-visible check. */
#define COBALT_CHECK(event, expr, msg)                                                             \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            cobalt_debug_report((event), __FILE__, __LINE__, #expr, (msg));                        \
        }                                                                                          \
    } while (0)
#else
#define COBALT_ASSERT(expr) ((void)0)
#define COBALT_CHECK(event, expr, msg) ((void)0)
#endif

#ifdef __cplusplus
}
#endif

#endif /* COBALT_DEBUG_ASSERT_H */
