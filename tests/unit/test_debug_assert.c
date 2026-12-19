/**
 * @file test_debug_assert.c
 * @brief Unit test for the debug assertion / diagnostic dispatch subsystem
 */
#include "cobalt/platform/debug_assert.h"
#include "test_framework.h"

#include <stddef.h>

typedef struct {
    int                  calls;
    cobalt_debug_event_t last_event;
    int                  last_line;
} capture_t;

static void capture_handler(cobalt_debug_event_t event,
                            const char          *file,
                            int                  line,
                            const char          *expr,
                            const char          *msg,
                            void                *user_data)
{
    (void)file;
    (void)expr;
    (void)msg;
    capture_t *cap = (capture_t *)user_data;
    cap->calls++;
    cap->last_event = event;
    cap->last_line  = line;
}

void test_debug_assert(void)
{
    capture_t cap = {0, COBALT_DEBUG_ASSERTION, 0};
    cobalt_debug_set_handler(capture_handler, &cap);

    cobalt_debug_report(COBALT_DEBUG_BOUNDS, __FILE__, __LINE__, "index < size", "oob");
    TEST_ASSERT(cap.calls == 1);
    TEST_ASSERT(cap.last_event == COBALT_DEBUG_BOUNDS);
    TEST_ASSERT(cap.last_line > 0);

    cobalt_debug_report(COBALT_DEBUG_ALLOC_CORRUPTION, __FILE__, __LINE__, "canary", NULL);
    TEST_ASSERT(cap.calls == 2);
    TEST_ASSERT(cap.last_event == COBALT_DEBUG_ALLOC_CORRUPTION);

#ifdef COBALT_DEBUG
    int before = cap.calls;
    COBALT_CHECK(COBALT_DEBUG_INVALID_ARG, 1 == 2, "intentional failure");
    TEST_ASSERT(cap.calls == before + 1);
    TEST_ASSERT(cap.last_event == COBALT_DEBUG_INVALID_ARG);

    before = cap.calls;
    COBALT_CHECK(COBALT_DEBUG_INVALID_ARG, 1 == 1, "should not fire");
    TEST_ASSERT(cap.calls == before);
#else
    int before = cap.calls;
    COBALT_CHECK(COBALT_DEBUG_INVALID_ARG, 1 == 2, "compiled out in release");
    TEST_ASSERT(cap.calls == before);
#endif

    /* Restore the default handler; emitting through it must not crash. */
    cobalt_debug_set_handler(NULL, NULL);
    cobalt_debug_report(COBALT_DEBUG_LEAK, __FILE__, __LINE__, "live == 0", "default path");
}
