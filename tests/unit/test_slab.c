/**
 * @file test_slab.c
 * @brief Unit test for slab allocator.
 */

#include "cobalt/memory/slab.h"
#include "test_framework.h"
#include <stdalign.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

void test_slab_basic(void)
{
    printf("Testing slab basic alloc/free...\n");

    size_t         sizes[]  = {sizeof(int), sizeof(double), sizeof(char[64])};
    size_t         counts[] = {8, 4, 2};
    cobalt_slab_t *slab     = cobalt_slab_create(sizes, counts, 3);
    TEST_ASSERT(slab != NULL);

    int    *a = (int *)cobalt_slab_alloc(slab, sizeof(int));
    double *b = (double *)cobalt_slab_alloc(slab, sizeof(double));
    char   *c = (char *)cobalt_slab_alloc(slab, 32);
    TEST_ASSERT(a != NULL && b != NULL && c != NULL);

    *a = 42;
    *b = 3.14;
    for (int i = 0; i < 32; i++) {
        c[i] = (char)(i + 'A');
    }

    TEST_ASSERT(*a == 42);
    TEST_ASSERT((*b > 3.0) && (*b < 4.0));

    cobalt_slab_free(slab, a);
    cobalt_slab_free(slab, b);
    cobalt_slab_free(slab, c);

    cobalt_slab_destroy(slab);
    printf("  Basic alloc/free: OK\n");
}

void test_slab_class_fit(void)
{
    printf("Testing size-class fitting...\n");

    size_t         sizes[]  = {sizeof(int), sizeof(double)};
    size_t         counts[] = {4, 4};
    cobalt_slab_t *slab     = cobalt_slab_create(sizes, counts, 2);
    TEST_ASSERT(slab != NULL);

    /* Request 2 bytes — should fit in sizeof(int) class */
    void *p = cobalt_slab_alloc(slab, 2);
    TEST_ASSERT(p != NULL);
    cobalt_slab_free(slab, p);

    /* Request exceeds all classes */
    TEST_ASSERT(cobalt_slab_alloc(slab, 1024) == NULL);

    cobalt_slab_destroy(slab);
    printf("  Size-class fitting: OK\n");
}

void test_slab_reuse(void)
{
    printf("Testing block reuse...\n");

    size_t         sizes[]  = {sizeof(int)};
    size_t         counts[] = {2};
    cobalt_slab_t *slab     = cobalt_slab_create(sizes, counts, 1);
    TEST_ASSERT(slab != NULL);

    int *a = (int *)cobalt_slab_alloc(slab, sizeof(int));
    int *b = (int *)cobalt_slab_alloc(slab, sizeof(int));
    TEST_ASSERT(a != NULL && b != NULL);

    cobalt_slab_free(slab, a);
    int *c = (int *)cobalt_slab_alloc(slab, sizeof(int));
    TEST_ASSERT(c != NULL);
    /* c should reuse a's block */
    *c = 99;
    TEST_ASSERT(*c == 99);

    cobalt_slab_free(slab, b);
    cobalt_slab_free(slab, c);
    cobalt_slab_destroy(slab);
    printf("  Block reuse: OK\n");
}

void test_slab_null_safe(void)
{
    printf("Testing null safety...\n");

    cobalt_slab_destroy(NULL);
    cobalt_slab_free(NULL, NULL);
    TEST_ASSERT(cobalt_slab_alloc(NULL, 8) == NULL);
    TEST_ASSERT(cobalt_slab_alloc(NULL, 0) == NULL);
    printf("  Null safety: OK\n");
}

typedef struct {
    cobalt_allocator_t base;
    int                alloc_calls;
    int                free_calls;
    int                fail_at;
} slab_fail_alloc_t;

static void *slab_fail_alloc(cobalt_allocator_t *self, size_t size)
{
    slab_fail_alloc_t *ctx = (slab_fail_alloc_t *)self;
    ctx->alloc_calls++;
    if (ctx->fail_at > 0 && ctx->alloc_calls >= ctx->fail_at) {
        return NULL;
    }
    return malloc(size);
}

static void slab_fail_free(cobalt_allocator_t *self, void *ptr)
{
    slab_fail_alloc_t *ctx = (slab_fail_alloc_t *)self;
    ctx->free_calls++;
    free(ptr);
}

static void *slab_fail_realloc(cobalt_allocator_t *self, void *ptr, size_t size)
{
    (void)self;
    return realloc(ptr, size);
}

void test_slab_oom_cleanup(void)
{
    printf("Testing slab partial-construction cleanup...\n");

    slab_fail_alloc_t *ctx = (slab_fail_alloc_t *)calloc(1, sizeof(*ctx));
    TEST_ASSERT(ctx != NULL);
    ctx->base.alloc   = slab_fail_alloc;
    ctx->base.free    = slab_fail_free;
    ctx->base.realloc = slab_fail_realloc;
    ctx->fail_at      = 3; /* slab control + class 0 succeed, class 1 fails */

    size_t sizes[]  = {16, 32};
    size_t counts[] = {4, 4};
    TEST_ASSERT(cobalt_slab_create_with_allocator(sizes, counts, 2, &ctx->base) == NULL);
    TEST_ASSERT(ctx->alloc_calls == 3);
    /* Both the slab control block and class 0 memory must be released. */
    TEST_ASSERT(ctx->free_calls == 2);
    free(ctx);

    printf("  Partial-construction cleanup: OK\n");
}

void test_slab_overflow_and_alignment(void)
{
    printf("Testing slab overflow and alignment guards...\n");

    size_t huge_sizes[]  = {SIZE_MAX};
    size_t huge_counts[] = {2};
    TEST_ASSERT(cobalt_slab_create(huge_sizes, huge_counts, 1) == NULL);

    size_t         sizes[]  = {2};
    size_t         counts[] = {2};
    cobalt_slab_t *slab     = cobalt_slab_create(sizes, counts, 1);
    TEST_ASSERT(slab != NULL);
    void *p = cobalt_slab_alloc(slab, 2);
    TEST_ASSERT(p != NULL);
    TEST_ASSERT(((uintptr_t)p % alignof(max_align_t)) == 0);
    cobalt_slab_free(slab, p);
    cobalt_slab_destroy(slab);

    printf("  Overflow and alignment guards: OK\n");
}

void test_slab(void)
{
    printf("Testing slab allocator...\n");
    test_slab_basic();
    test_slab_class_fit();
    test_slab_reuse();
    test_slab_null_safe();
    test_slab_oom_cleanup();
    test_slab_overflow_and_alignment();
    printf("  Slab tests completed\n");
}
