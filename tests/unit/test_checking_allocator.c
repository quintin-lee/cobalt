/**
 * @file test_checking_allocator.c
 * @brief Unit test for the hardened checking allocator
 */
#include "cobalt/container/vector.h"
#include "cobalt/memory/checking_allocator.h"
#include "test_framework.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    int                         calls;
    cobalt_checking_violation_t kinds[16];
} violation_log_t;

static void log_violation(cobalt_checking_violation_t violation, const char *msg, void *user_data)
{
    (void)msg;
    violation_log_t *log = (violation_log_t *)user_data;
    if (log->calls < 16) {
        log->kinds[log->calls] = violation;
    }
    log->calls++;
}

void test_checking_allocator(void)
{
    cobalt_checking_allocator_t *ca = cobalt_checking_allocator_create();
    TEST_ASSERT(ca != NULL);
    cobalt_allocator_t *base = cobalt_checking_allocator_base(ca);
    TEST_ASSERT(base != NULL);

    violation_log_t log = {0, {0}};
    cobalt_checking_allocator_set_violation_handler(ca, log_violation, &log);

    /* Normal lifecycle. */
    unsigned char *p = (unsigned char *)base->alloc(base, 32);
    TEST_ASSERT(p != NULL);
    TEST_ASSERT(cobalt_checking_allocator_live_blocks(ca) == 1);
    memset(p, 0xAA, 32);
    base->free(base, p);
    TEST_ASSERT(cobalt_checking_allocator_live_blocks(ca) == 0);
    TEST_ASSERT(log.calls == 0);

    /* Back-canary corruption is detected on free. */
    p     = (unsigned char *)base->alloc(base, 16);
    p[16] = 0; /* still inside the raw block, but past the requested size */
    base->free(base, p);
    TEST_ASSERT(log.calls == 1);
    TEST_ASSERT(log.kinds[0] == COBALT_CHECKING_BAD_CANARY);

    /* Double free is distinguished from a foreign pointer. */
    p = (unsigned char *)base->alloc(base, 8);
    base->free(base, p);
    base->free(base, p);
    TEST_ASSERT(log.calls == 2);
    TEST_ASSERT(log.kinds[1] == COBALT_CHECKING_DOUBLE_FREE);

    /* Foreign pointer is reported and not passed to free(). */
    int stack_value = 0;
    base->free(base, &stack_value);
    TEST_ASSERT(log.calls == 3);
    TEST_ASSERT(log.kinds[2] == COBALT_CHECKING_FOREIGN_POINTER);

    /* realloc preserves the common prefix. */
    int *ints = (int *)base->alloc(base, 3 * sizeof(int));
    ints[0]   = 11;
    ints[1]   = 22;
    ints[2]   = 33;
    ints      = (int *)base->realloc(base, ints, 6 * sizeof(int));
    TEST_ASSERT(ints != NULL);
    TEST_ASSERT(ints[0] == 11 && ints[1] == 22 && ints[2] == 33);
    base->free(base, ints);
    TEST_ASSERT(cobalt_checking_allocator_violation_count(ca) == 3);

    /* Leak report: the deliberately leaked block is counted and reported. */
    (void)base->alloc(base, 10);
    TEST_ASSERT(cobalt_checking_allocator_live_blocks(ca) == 1);
    FILE *sink = cobalt_test_tmpfile();
    TEST_ASSERT(cobalt_checking_allocator_report(ca, sink) == 1);
    if (sink) {
        fclose(sink);
    }
    cobalt_checking_allocator_destroy(ca);
    TEST_ASSERT(log.calls == 4);
    TEST_ASSERT(log.kinds[3] == COBALT_CHECKING_LEAK);

    /* Injection into a container: all container memory returns to the checker. */
    cobalt_checking_allocator_t *ca2 = cobalt_checking_allocator_create();
    TEST_ASSERT(ca2 != NULL);
    cobalt_allocator_t *base2 = cobalt_checking_allocator_base(ca2);
    violation_log_t     log2  = {0, {0}};
    cobalt_checking_allocator_set_violation_handler(ca2, log_violation, &log2);

    cobalt_vector_t *vec = cobalt_vector_create_with_allocator(4, base2);
    TEST_ASSERT(vec != NULL);
    int a = 1, b = 2;
    TEST_ASSERT(cobalt_vector_push(vec, &a) == 0);
    TEST_ASSERT(cobalt_vector_push(vec, &b) == 0);
    cobalt_vector_destroy(vec);
    TEST_ASSERT(cobalt_checking_allocator_live_blocks(ca2) == 0);
    TEST_ASSERT(log2.calls == 0);
    cobalt_checking_allocator_destroy(ca2);
}
