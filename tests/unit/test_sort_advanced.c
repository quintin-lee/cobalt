/**
 * @file test_sort_advanced.c
 * @brief Unit tests for stable sort, allocator-aware sort variants and partition/unique helpers.
 */

#include "cobalt/algorithm/functional.h"
#include "cobalt/algorithm/sort.h"
#include "cobalt/memory/allocator.h"
#include "test_framework.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int cmp_int(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

typedef struct {
    uint64_t high;
    uint64_t low;
} test_u128_t;

static int cmp_u128(const void *a, const void *b)
{
    const test_u128_t *x = (const test_u128_t *)a;
    const test_u128_t *y = (const test_u128_t *)b;
    if (x->high != y->high) {
        return (x->high > y->high) - (x->high < y->high);
    }
    return (x->low > y->low) - (x->low < y->low);
}

void test_sort_stable(void)
{
    printf("Testing cobalt_stable_sort...\n");

    int    arr[] = {5, 3, 8, 1, 3, 2};
    size_t n     = sizeof(arr) / sizeof(arr[0]);
    cobalt_stable_sort(arr, n, sizeof(int), cmp_int);

    TEST_ASSERT(arr[0] == 1);
    TEST_ASSERT(arr[1] == 2);
    TEST_ASSERT(arr[2] == 3);
    TEST_ASSERT(arr[3] == 3);
    TEST_ASSERT(arr[4] == 5);
    TEST_ASSERT(arr[5] == 8);
    printf("  stable_sort: OK\n");
}

typedef struct {
    int key;
    int original_index;
} stable_item_t;

static int cmp_stable_item(const void *a, const void *b)
{
    const stable_item_t *x = (const stable_item_t *)a;
    const stable_item_t *y = (const stable_item_t *)b;
    return (x->key > y->key) - (x->key < y->key);
}

static int g_stable_sort_cmp_count = 0;
static int cmp_stable_item_counted(const void *a, const void *b)
{
    g_stable_sort_cmp_count++;
    return cmp_stable_item(a, b);
}

void test_stable_sort_large(void)
{
    printf("Testing cobalt_stable_sort stability on 10,000 items...\n");
    size_t         count = 10000;
    stable_item_t *items = (stable_item_t *)malloc(count * sizeof(stable_item_t));
    TEST_ASSERT(items != NULL);

    /* 1. Large array with duplicate keys (100 distinct keys across 10,000 items) */
    for (size_t i = 0; i < count; i++) {
        items[i].key            = (int)(i % 100);
        items[i].original_index = (int)i;
    }

    cobalt_stable_sort(items, count, sizeof(stable_item_t), cmp_stable_item);

    for (size_t i = 0; i < count; i++) {
        if (i > 0) {
            TEST_ASSERT(items[i].key >= items[i - 1].key);
            if (items[i].key == items[i - 1].key) {
                TEST_ASSERT(items[i].original_index > items[i - 1].original_index);
            }
        }
    }

    /* 2. Pre-sorted array (verifying O(N) linear pass) */
    for (size_t i = 0; i < count; i++) {
        items[i].key            = (int)(i / 10);
        items[i].original_index = (int)i;
    }
    g_stable_sort_cmp_count = 0;
    cobalt_stable_sort(items, count, sizeof(stable_item_t), cmp_stable_item_counted);
    for (size_t i = 0; i < count; i++) {
        if (i > 0) {
            TEST_ASSERT(items[i].key >= items[i - 1].key);
            if (items[i].key == items[i - 1].key) {
                TEST_ASSERT(items[i].original_index > items[i - 1].original_index);
            }
        }
    }
    /* O(N) linear pass: run detection completes in N - 1 comparisons */
    TEST_ASSERT(g_stable_sort_cmp_count < (int)count);

    /* 3. Strictly descending array */
    for (size_t i = 0; i < count; i++) {
        items[i].key            = (int)(count - i);
        items[i].original_index = (int)i;
    }
    g_stable_sort_cmp_count = 0;
    cobalt_stable_sort(items, count, sizeof(stable_item_t), cmp_stable_item_counted);
    for (size_t i = 0; i < count; i++) {
        TEST_EQUAL(items[i].key, (int)(i + 1));
        TEST_EQUAL(items[i].original_index, (int)(count - 1 - i));
    }
    /* O(N) linear pass: strictly descending run reversed in N - 1 comparisons */
    TEST_ASSERT(g_stable_sort_cmp_count < (int)count);

    free(items);
    printf("  stable_sort large: OK\n");
}

void test_stable_sort_guards(void)
{
    printf("Testing cobalt_stable_sort guard early-returns...\n");

    /* Each guard returns immediately without touching the array, so a
       known-unsorted buffer must remain unsorted when a degenerate argument
       triggers the early return. */

    /* NULL base: no crash, nothing to observe on a null input */
    cobalt_stable_sort(NULL, 4, sizeof(int), cmp_int);

    /* nmemb == 0 and nmemb == 1: below the work threshold, array untouched */
    int single[] = {5, 3, 1, 8};
    cobalt_stable_sort(single, 0, sizeof(int), cmp_int);
    TEST_EQUAL(single[0], 5);
    cobalt_stable_sort(single, 1, sizeof(int), cmp_int);
    TEST_EQUAL(single[0], 5);

    /* size == 0: no crash */
    int zero_size[] = {5, 3, 1, 8};
    cobalt_stable_sort(zero_size, 4, 0, cmp_int);
    TEST_EQUAL(zero_size[0], 5); /* unchanged */

    /* NULL comparator: rejected, array untouched */
    cobalt_stable_sort(single, 4, sizeof(int), NULL);
    TEST_EQUAL(single[0], 5); /* still unsorted: the sort never ran */

    printf("  stable_sort guards: OK\n");
}

void test_sort_partition(void)
{
    printf("Testing cobalt_partition...\n");

    int    arr[] = {9, 3, 7, 1, 5, 4, 8, 2};
    size_t n     = sizeof(arr) / sizeof(arr[0]);
    int    pivot = 5;

    size_t idx = cobalt_partition(arr, n, sizeof(int), &pivot, cmp_int);

    TEST_ASSERT(idx > 0 && idx <= n);
    for (size_t i = 0; i < idx; i++) {
        TEST_ASSERT(arr[i] < pivot);
    }
    for (size_t i = idx; i < n; i++) {
        TEST_ASSERT(arr[i] >= pivot);
    }
    printf("  partition: OK\n");
}

void test_partition_edge_cases(void)
{
    printf("Testing cobalt_partition edge cases...\n");

    /* 1. All elements < pivot (returns nmemb) */
    {
        int    arr[] = {1, 2, 3, 4, 5};
        size_t n     = sizeof(arr) / sizeof(arr[0]);
        int    pivot = 10;
        size_t idx   = cobalt_partition(arr, n, sizeof(int), &pivot, cmp_int);
        TEST_EQUAL(idx, n);
        for (size_t i = 0; i < n; i++) {
            TEST_ASSERT(arr[i] < pivot);
        }
    }

    /* 2. All elements >= pivot (returns 0) */
    {
        int    arr[] = {10, 20, 30, 40, 50};
        size_t n     = sizeof(arr) / sizeof(arr[0]);
        int    pivot = 5;
        size_t idx   = cobalt_partition(arr, n, sizeof(int), &pivot, cmp_int);
        TEST_EQUAL(idx, 0U);
        for (size_t i = 0; i < n; i++) {
            TEST_ASSERT(arr[i] >= pivot);
        }
    }

    /* 3. Array with identical elements equal to pivot */
    {
        int    arr[] = {7, 7, 7, 7, 7};
        size_t n     = sizeof(arr) / sizeof(arr[0]);
        int    pivot = 7;
        size_t idx   = cobalt_partition(arr, n, sizeof(int), &pivot, cmp_int);
        TEST_EQUAL(idx, 0U);
        for (size_t i = 0; i < n; i++) {
            TEST_ASSERT(arr[i] >= pivot);
        }
    }

    /* 4. 16-byte structs (test_u128_t) partition */
    {
        test_u128_t arr[] = {
            {3, 10},
            {1, 20},
            {5, 0},
            {2, 5},
            {4, 15},
            {1, 10},
        };
        size_t      n     = sizeof(arr) / sizeof(arr[0]);
        test_u128_t pivot = {3, 0};
        size_t      idx   = cobalt_partition(arr, n, sizeof(test_u128_t), &pivot, cmp_u128);
        TEST_ASSERT(idx > 0 && idx < n);
        for (size_t i = 0; i < idx; i++) {
            TEST_ASSERT(cmp_u128(&arr[i], &pivot) < 0);
        }
        for (size_t i = idx; i < n; i++) {
            TEST_ASSERT(cmp_u128(&arr[i], &pivot) >= 0);
        }
    }

    /* 5. Edge cases: base == NULL, nmemb == 0, size == 0, compar == NULL, pivot == NULL */
    {
        int arr[] = {1, 2, 3};
        int pivot = 2;
        TEST_EQUAL(cobalt_partition(NULL, 3, sizeof(int), &pivot, cmp_int), 0U);
        TEST_EQUAL(cobalt_partition(arr, 0, sizeof(int), &pivot, cmp_int), 0U);
        TEST_EQUAL(cobalt_partition(arr, 3, 0, &pivot, cmp_int), 0U);
        TEST_EQUAL(cobalt_partition(arr, 3, sizeof(int), &pivot, NULL), 0U);
        TEST_EQUAL(cobalt_partition(arr, 3, sizeof(int), NULL, cmp_int), 0U);

        TEST_EQUAL(cobalt_partition_with_alloc(NULL, 3, sizeof(int), &pivot, cmp_int, NULL), 0U);
        TEST_EQUAL(cobalt_partition_with_alloc(arr, 0, sizeof(int), &pivot, cmp_int, NULL), 0U);
        TEST_EQUAL(cobalt_partition_with_alloc(arr, 3, 0, &pivot, cmp_int, NULL), 0U);
        TEST_EQUAL(cobalt_partition_with_alloc(arr, 3, sizeof(int), &pivot, NULL, NULL), 0U);
        TEST_EQUAL(cobalt_partition_with_alloc(arr, 3, sizeof(int), NULL, cmp_int, NULL), 0U);
    }

    printf("  partition edge cases: OK\n");
}

void test_sort_unique(void)
{
    printf("Testing cobalt_unique...\n");

    int    arr[]  = {1, 1, 2, 3, 3, 3, 4, 5, 5};
    size_t n      = sizeof(arr) / sizeof(arr[0]);
    size_t result = cobalt_unique(arr, &n, sizeof(int), cmp_int);

    TEST_ASSERT(result == 5);
    TEST_ASSERT(arr[0] == 1);
    TEST_ASSERT(arr[1] == 2);
    TEST_ASSERT(arr[2] == 3);
    TEST_ASSERT(arr[3] == 4);
    TEST_ASSERT(arr[4] == 5);
    printf("  unique: OK\n");
}

/* -------------------------------------------------------------------------- */
/* cobalt _with_alloc balance tests                                           */
/* -------------------------------------------------------------------------- */

static char   mock_sort_buf[4096];
static size_t mock_sort_off         = 0;
static int    mock_sort_alloc_count = 0;
static int    mock_sort_free_count  = 0;

static void *mock_sort_alloc(cobalt_allocator_t *self, size_t size)
{
    (void)self;
    mock_sort_alloc_count++;
    if (mock_sort_off + size > sizeof(mock_sort_buf)) {
        return NULL;
    }
    void *ptr = &mock_sort_buf[mock_sort_off];
    mock_sort_off += size;
    return ptr;
}

static void mock_sort_free(cobalt_allocator_t *self, void *ptr)
{
    (void)self;
    (void)ptr;
    mock_sort_free_count++;
}

static void *mock_sort_realloc(cobalt_allocator_t *self, void *ptr, size_t new_size)
{
    (void)self;
    (void)ptr;
    (void)new_size;
    return NULL;
}

static cobalt_allocator_t mock_sort_alloc_inst = {
    .alloc   = mock_sort_alloc,
    .free    = mock_sort_free,
    .realloc = mock_sort_realloc,
};

static void mock_sort_reset(void)
{
    mock_sort_off         = 0;
    mock_sort_alloc_count = 0;
    mock_sort_free_count  = 0;
}

void test_sort_with_alloc(void)
{
    printf("Testing sort _with_alloc APIs...\n");
    cobalt_allocator_t *a = &mock_sort_alloc_inst;

    /* insertion_sort_with_alloc */
    mock_sort_reset();
    int arr1[] = {5, 3, 8, 1, 9};
    cobalt_insertion_sort_with_alloc(arr1, 5, sizeof(int), cmp_int, a);
    TEST_ASSERT(arr1[0] == 1);
    TEST_ASSERT(arr1[1] == 3);
    TEST_ASSERT(arr1[2] == 5);
    TEST_ASSERT(arr1[3] == 8);
    TEST_ASSERT(arr1[4] == 9);
    TEST_ASSERT(mock_sort_alloc_count > 0);
    TEST_ASSERT(mock_sort_free_count > 0);

    /* stable_sort_with_alloc */
    mock_sort_reset();
    int arr2[] = {5, 3, 8, 1, 3, 2};
    cobalt_stable_sort_with_alloc(arr2, 6, sizeof(int), cmp_int, a);
    TEST_ASSERT(arr2[0] == 1);
    TEST_ASSERT(arr2[1] == 2);
    TEST_ASSERT(arr2[2] == 3);
    TEST_ASSERT(arr2[3] == 3);
    TEST_ASSERT(arr2[4] == 5);
    TEST_ASSERT(arr2[5] == 8);

    /* stable_sort_with_alloc large (> 24 items) to verify scratch buffer allocation */
    mock_sort_reset();
    int arr2_large[64];
    for (int i = 0; i < 64; i++) {
        arr2_large[i] = (64 - i) % 17;
    }
    cobalt_stable_sort_with_alloc(arr2_large, 64, sizeof(int), cmp_int, a);
    for (int i = 1; i < 64; i++) {
        TEST_ASSERT(arr2_large[i - 1] <= arr2_large[i]);
    }
    TEST_ASSERT(mock_sort_alloc_count > 0);
    TEST_ASSERT(mock_sort_alloc_count == mock_sort_free_count);

    /* stable_sort_with_alloc with NULL allocator falls back to system */
    int arr2_null[] = {3, 1, 2};
    cobalt_stable_sort_with_alloc(arr2_null, 3, sizeof(int), cmp_int, NULL);
    TEST_ASSERT(arr2_null[0] == 1);
    TEST_ASSERT(arr2_null[1] == 2);
    TEST_ASSERT(arr2_null[2] == 3);

    /* partition_with_alloc */
    mock_sort_reset();
    int    arr3[] = {9, 3, 7, 1, 5, 4, 8, 2};
    int    pivot  = 5;
    size_t idx    = cobalt_partition_with_alloc(arr3, 8, sizeof(int), &pivot, cmp_int, a);
    TEST_ASSERT(idx > 0 && idx <= 8);
    for (size_t i = 0; i < idx; i++) {
        TEST_ASSERT(arr3[i] < pivot);
    }
    for (size_t i = idx; i < 8; i++) {
        TEST_ASSERT(arr3[i] >= pivot);
    }
    /* partition_with_alloc performs zero allocations: partitioning is
     * in-place, so the injected allocator is never touched. */
    TEST_ASSERT(mock_sort_alloc_count == 0);
    TEST_ASSERT(mock_sort_free_count == 0);

    /* cobalt_partition should perform zero allocations */
    mock_sort_reset();
    int    arr3_zero[] = {9, 3, 7, 1, 5, 4, 8, 2};
    size_t idx_zero    = cobalt_partition(arr3_zero, 8, sizeof(int), &pivot, cmp_int);
    TEST_ASSERT(idx_zero > 0 && idx_zero <= 8);
    TEST_ASSERT(mock_sort_alloc_count == 0);
    TEST_ASSERT(mock_sort_free_count == 0);

    /* NULL allocator falls back to system */
    int arr4[] = {3, 1, 2};
    cobalt_insertion_sort_with_alloc(arr4, 3, sizeof(int), cmp_int, NULL);
    TEST_ASSERT(arr4[0] == 1);
    TEST_ASSERT(arr4[1] == 2);
    TEST_ASSERT(arr4[2] == 3);

    printf("  _with_alloc balance: OK\n");
}
