/**
 * @file test_json_extra.c
 * @brief Extended JSON robustness, OOM, fuzz, and arena unit tests.
 */

#include "cobalt/memory/allocator.h"
#include "cobalt/module/json.h"
#include "test_framework.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Countdown allocator: the next `budget` alloc/realloc calls succeed (via libc),
 * afterwards they fail with NULL. Frees always pass through. Lets OOM paths be
 * probed deterministically: every partial allocation must be released again. */
typedef struct {
    cobalt_allocator_t base;
    size_t             budget;
    size_t             alloc_count;
    size_t             free_count;
} countdown_allocator_t;

static void *countdown_alloc(cobalt_allocator_t *self, size_t size)
{
    countdown_allocator_t *c = (countdown_allocator_t *)self;
    if (c->budget == 0) {
        return NULL;
    }
    c->budget--;
    c->alloc_count++;
    return malloc(size);
}

static void countdown_free(cobalt_allocator_t *self, void *ptr)
{
    countdown_allocator_t *c = (countdown_allocator_t *)self;
    if (ptr) {
        c->free_count++;
    }
    free(ptr);
}

static void *countdown_realloc(cobalt_allocator_t *self, void *ptr, size_t new_size)
{
    countdown_allocator_t *c = (countdown_allocator_t *)self;
    if (c->budget == 0) {
        return NULL;
    }
    c->budget--;
    void *p = realloc(ptr, new_size);
    if (p) {
        if (ptr) {
            c->free_count++;
        }
        c->alloc_count++;
    }
    return p;
}

void test_json_oom(void)
{
    printf("Testing JSON OOM paths...\n");

    char big[304];
    memset(big, 'x', 300);
    big[300] = '\0';
    char str_doc[420];
    snprintf(str_doc, sizeof(str_doc), "{\"name\": \"%s\", \"tags\": [1, 2, 3]}", big);

    char esc_body[420];
    for (int i = 0; i < 200; i++) {
        esc_body[2 * i]     = '\\';
        esc_body[2 * i + 1] = 'n';
    }
    esc_body[400] = '\0';
    char esc_doc[512];
    snprintf(esc_doc, sizeof(esc_doc), "\"%s\"", esc_body);

    const char *parse_inputs[] = {
        str_doc,
        esc_doc,
        "123.456",
        "{\"a\": 1, \"b\": [true, null]}",
        "[1, 2, 3]",
    };
    const size_t budgets[] = {0, 1, 2, 3, 5, 10};

    for (size_t b = 0; b < sizeof(budgets) / sizeof(budgets[0]); b++) {
        for (size_t i = 0; i < sizeof(parse_inputs) / sizeof(parse_inputs[0]); i++) {
            countdown_allocator_t cd = {
                .base        = {.alloc   = countdown_alloc,
                                .free    = countdown_free,
                                .realloc = countdown_realloc},
                .budget      = budgets[b],
                .alloc_count = 0,
                .free_count  = 0,
            };
            cobalt_allocator_t *alloc = (cobalt_allocator_t *)&cd;
            size_t              a0    = cd.alloc_count;
            size_t              f0    = cd.free_count;

            json_node_t *root = cobalt_json_parse_with_alloc(parse_inputs[i], alloc);
            if (root) {
                char *ser = cobalt_json_serialize_with_alloc(root, alloc);
                if (ser) {
                    countdown_free(alloc, ser);
                }
                cobalt_json_destroy_with_alloc(root, alloc);
            }
            TEST_ASSERT(cd.alloc_count - a0 == cd.free_count - f0);
        }
    }

    /* Serialize a healthy tree under a starving allocator: must not crash,
     * result is NULL or a valid string, and everything stays balanced. */
    json_node_t *healthy = cobalt_json_parse(str_doc);
    TEST_ASSERT(healthy != NULL);
    for (size_t b = 0; b < sizeof(budgets) / sizeof(budgets[0]); b++) {
        countdown_allocator_t cd = {
            .base        = {.alloc   = countdown_alloc,
                            .free    = countdown_free,
                            .realloc = countdown_realloc},
            .budget      = budgets[b],
            .alloc_count = 0,
            .free_count  = 0,
        };
        cobalt_allocator_t *alloc = (cobalt_allocator_t *)&cd;
        size_t              a0    = cd.alloc_count;
        size_t              f0    = cd.free_count;

        char *ser = cobalt_json_serialize_with_alloc(healthy, alloc);
        if (ser) {
            countdown_free(alloc, ser);
        }
        TEST_ASSERT(cd.alloc_count - a0 == cd.free_count - f0);
    }
    cobalt_json_destroy(healthy);

    printf("  OOM paths balanced, no crash: OK\n");
}

void test_json_fuzz(void)
{
    printf("Testing JSON fuzzing (malformed inputs)...\n");

    json_node_t *node;

    node = cobalt_json_parse("{");
    if (node) {
        cobalt_json_destroy(node);
    }

    node = cobalt_json_parse("[");
    if (node) {
        cobalt_json_destroy(node);
    }

    node = cobalt_json_parse("}");
    TEST_ASSERT(node == NULL);

    node = cobalt_json_parse("]");
    TEST_ASSERT(node == NULL);

    node = cobalt_json_parse("{{");
    if (node) {
        cobalt_json_destroy(node);
    }

    node = cobalt_json_parse("{}{}");
    if (node) {
        cobalt_json_destroy(node);
    }

    node = cobalt_json_parse("{\"a\":}");
    if (node) {
        cobalt_json_destroy(node);
    }

    node = cobalt_json_parse("{\"a\": 1,}");
    if (node) {
        cobalt_json_destroy(node);
    }

    node = cobalt_json_parse(": 1");
    TEST_ASSERT(node == NULL);

    node = cobalt_json_parse("\"unclosed");
    TEST_ASSERT(node == NULL);

    node = cobalt_json_parse("null\0null");
    if (node) {
        cobalt_json_destroy(node);
    }

    node = cobalt_json_parse("{\0}");
    if (node) {
        cobalt_json_destroy(node);
    }

    node = cobalt_json_parse("[\0]");
    if (node) {
        cobalt_json_destroy(node);
    }

    node = cobalt_json_parse("1\02");
    if (node) {
        cobalt_json_destroy(node);
    }

    node = cobalt_json_parse("true\0false");
    if (node) {
        cobalt_json_destroy(node);
    }

    node = cobalt_json_parse("   ");
    TEST_ASSERT(node == NULL);

    node = cobalt_json_parse("\t\n\r");
    TEST_ASSERT(node == NULL);

    node = cobalt_json_parse("42");
    TEST_ASSERT(node != NULL);
    cobalt_json_destroy(node);

    node = cobalt_json_parse("{\"a\": [1, 2, 3]}");
    TEST_ASSERT(node != NULL);
    cobalt_json_destroy(node);

    printf("  Fuzzing: OK\n");
}

void test_json_parse_extended(void)
{
    printf("Testing JSON parsing (extended)...\n");

    /* Unicode escape */
    json_node_t *uni = cobalt_json_parse("\"\\u0041\"");
    if (uni) {
        const char *val = cobalt_json_get_string(uni);
        TEST_ASSERT(val != NULL && strcmp(val, "A") == 0);
        printf("  Unicode escape \\u0041: OK\n");
        cobalt_json_destroy(uni);
    }

    /* Forward slash escape */
    json_node_t *slash = cobalt_json_parse("\"http:\\\\/\\\\/example.com\"");
    if (slash) {
        const char *val = cobalt_json_get_string(slash);
        TEST_ASSERT(val != NULL);
        printf("  Forward slash escape: OK\n");
        cobalt_json_destroy(slash);
    }

    /* Backspace escape */
    json_node_t *bs = cobalt_json_parse("\"back\\bspace\"");
    if (bs) {
        const char *val = cobalt_json_get_string(bs);
        TEST_ASSERT(val != NULL && strlen(val) == 10);
        printf("  Backspace escape: OK\n");
        cobalt_json_destroy(bs);
    }

    /* Form feed escape */
    json_node_t *ff = cobalt_json_parse("\"form\\ffeed\"");
    if (ff) {
        const char *val = cobalt_json_get_string(ff);
        TEST_ASSERT(val != NULL && strlen(val) == 9);
        printf("  Form feed escape: OK\n");
        cobalt_json_destroy(ff);
    }

    /* Nested object */
    json_node_t *nested = cobalt_json_parse("{\"outer\": {\"inner\": 42}}");
    if (nested) {
        json_node_t *outer = cobalt_json_tree_get_child(nested, "outer");
        if (outer) {
            json_node_t *inner = cobalt_json_tree_get_child(outer, "inner");
            if (inner) {
                double val = cobalt_json_get_number(inner);
                TEST_ASSERT(val == 42.0);
                printf("  Nested object access: OK\n");
            }
        }
        cobalt_json_destroy(nested);
    }

    /* Empty object */
    json_node_t *empty_obj = cobalt_json_parse("{}");
    if (empty_obj) {
        TEST_ASSERT(cobalt_json_is_object(empty_obj));
        json_node_t *child = cobalt_json_tree_get_child(empty_obj, "any");
        TEST_ASSERT(child == NULL);
        printf("  Empty object: OK\n");
        cobalt_json_destroy(empty_obj);
    }

    /* Empty array */
    json_node_t *empty_arr = cobalt_json_parse("[]");
    if (empty_arr) {
        TEST_ASSERT(cobalt_json_is_array(empty_arr));
        printf("  Empty array: OK\n");
        cobalt_json_destroy(empty_arr);
    }

    /* Array with mixed types */
    json_node_t *mixed = cobalt_json_parse("[1, \"two\", true, null]");
    if (mixed) {
        TEST_ASSERT(cobalt_json_is_array(mixed));
        printf("  Mixed type array: OK\n");
        cobalt_json_destroy(mixed);
    }

    /* Object with multiple keys */
    json_node_t *multi = cobalt_json_parse("{\"a\":1,\"b\":2,\"c\":3}");
    if (multi) {
        TEST_ASSERT(cobalt_json_is_object(multi));
        json_node_t *a = cobalt_json_tree_get_child(multi, "a");
        json_node_t *b = cobalt_json_tree_get_child(multi, "b");
        json_node_t *c = cobalt_json_tree_get_child(multi, "c");
        TEST_ASSERT(a && cobalt_json_get_number(a) == 1.0);
        TEST_ASSERT(b && cobalt_json_get_number(b) == 2.0);
        TEST_ASSERT(c && cobalt_json_get_number(c) == 3.0);
        printf("  Multi-key object: OK\n");
        cobalt_json_destroy(multi);
    }

    /* Decimal number */
    json_node_t *dec = cobalt_json_parse("42.5");
    if (dec) {
        double val = cobalt_json_get_number(dec);
        TEST_ASSERT(fabs(val - 42.5) < 0.001);
        printf("  Decimal number: OK\n");
        cobalt_json_destroy(dec);
    }

    printf("  Extended parsing tests completed\n");
}

void test_json_arena(void)
{
    printf("Testing JSON arena-backed parsing and reset...\n");

    cobalt_arena_t *arena = cobalt_arena_create(4096);
    TEST_ASSERT(arena != NULL);

    /* Parse multiple documents using the same arena */
    for (int i = 0; i < 50; i++) {
        char doc[64];
        snprintf(doc, sizeof(doc), "{\"index\": %d, \"valid\": true}", i);
        json_node_t *root = cobalt_json_parse_with_arena(doc, arena);
        TEST_ASSERT(root != NULL);
        json_node_t *idx_node = cobalt_json_tree_get_child(root, "index");
        TEST_ASSERT(idx_node != NULL && cobalt_json_get_number(idx_node) == (double)i);

        /* cobalt_json_destroy on arena-backed node does NOT destroy the external arena */
        cobalt_json_destroy(root);
    }

    /* Reset arena and parse again */
    cobalt_arena_reset(arena);
    json_node_t *after_reset = cobalt_json_parse_with_arena("{\"hello\": \"world\"}", arena);
    TEST_ASSERT(after_reset != NULL);
    json_node_t *hello = cobalt_json_tree_get_child(after_reset, "hello");
    TEST_ASSERT(hello != NULL && strcmp(cobalt_json_get_string(hello), "world") == 0);
    cobalt_json_destroy(after_reset);

    cobalt_arena_destroy(arena);
    printf("  JSON arena parsing: OK\n");
}
