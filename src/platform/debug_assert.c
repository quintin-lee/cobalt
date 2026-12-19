/**
 * @file debug_assert.c
 * @brief Implementation of the runtime diagnostic dispatch
 */
#include "cobalt/platform/debug_assert.h"

#include <stdatomic.h>

/* Atomics keep handler replacement safe against diagnostics emitted from
 * other threads (EBR / threadpool / eventloop can all reach checked APIs). */
static _Atomic(cobalt_debug_handler_t) s_handler   = NULL;
static _Atomic(void *)                 s_user_data = NULL;

static const char *event_name(cobalt_debug_event_t event)
{
    switch (event) {
    case COBALT_DEBUG_ASSERTION:
        return "assertion";
    case COBALT_DEBUG_BOUNDS:
        return "bounds";
    case COBALT_DEBUG_INVALID_ARG:
        return "invalid argument";
    case COBALT_DEBUG_ALLOC_CORRUPTION:
        return "allocation corruption";
    case COBALT_DEBUG_LEAK:
        return "leak";
    default:
        return "unknown";
    }
}

void cobalt_debug_set_handler(cobalt_debug_handler_t handler, void *user_data)
{
    atomic_store_explicit(&s_handler, handler, memory_order_release);
    atomic_store_explicit(&s_user_data, user_data, memory_order_release);
}

void cobalt_debug_report(
    cobalt_debug_event_t event, const char *file, int line, const char *expr, const char *msg)
{
    cobalt_debug_handler_t handler = atomic_load_explicit(&s_handler, memory_order_acquire);
    if (handler) {
        void *user_data = atomic_load_explicit(&s_user_data, memory_order_acquire);
        handler(event, file, line, expr, msg, user_data);
        return;
    }

    fprintf(stderr, "[cobalt] %s: %s:%d: check '%s' failed", event_name(event), file, line, expr);
    if (msg) {
        fprintf(stderr, " (%s)", msg);
    }
    fputc('\n', stderr);
}
