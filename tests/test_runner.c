#include "test_framework.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Process-wide assertion counter (declared in test_framework.h); the runner
 * prints its summary after the suite finishes. */
TestResults g_test_results = {0, 0, 0};

/* The 48 ctest modules map to 56 test files: eight files
 * (eventloop_advanced, json_extra, shm_channel, shm_fork, shm_ring, shm_win,
 * sort_advanced, threadsafewrapper_stress) hold helper suites that are
 * invoked from their parent module's entry point (e.g. test_eventloop(),
 * test_shm(), test_sort()), not registered separately. */

void test_platform(void);
void test_abi(void);
void test_debug_assert(void);
void test_checking_allocator(void);
void test_allocator_inject(void);
void test_thread_safety(void);
void test_threadsafewrapper(void);
void test_string(void);
void test_atomic(void);
void test_allocator(void);
void test_arena(void);
void test_pool(void);
void test_slab(void);
void test_error(void);
void test_error_stack(void);
void test_logger(void);
void test_object(void);
void test_class(void);
void test_interface(void);
void test_vector(void);
void test_list(void);
void test_hashmap(void);
void test_treemap(void);
void test_sort(void);
void test_functional(void);
void test_stream(void);
void test_json(void);
void test_json_sax(void);
void test_eventloop(void);
void test_stack(void);
void test_queue(void);
void test_lfqueue(void);
void test_set(void);
void test_deque(void);
void test_iterator(void);
void test_map_interface(void);
void test_sequence(void);
void test_thread(void);
void test_platform_utils(void);
void test_threadpool(void);
void test_buffer(void);
void test_parallel_sort(void);
void test_taskgraph(void);
void test_regex(void);
void test_ebr(void);
void test_lfskiplist(void);
void test_lfhashmap(void);
void test_shm(void);

typedef struct {
    const char *name;
    void (*func)(void);
} TestEntry;

static const TestEntry test_registry[] = {
    {"platform", test_platform},
    {"debug_assert", test_debug_assert},
    {"checking_allocator", test_checking_allocator},
    {"atomic", test_atomic},
    {"allocator", test_allocator},
    {"allocator_inject", test_allocator_inject},
    {"arena", test_arena},
    {"slab", test_slab},
    {"pool", test_pool},
    {"error", test_error},
    {"error_stack", test_error_stack},
    {"logger", test_logger},
    {"object", test_object},
    {"class", test_class},
    {"interface", test_interface},
    {"vector", test_vector},
    {"list", test_list},
    {"hashmap", test_hashmap},
    {"treemap", test_treemap},
    {"string", test_string},
    {"functional", test_functional},
    {"sort", test_sort},
    {"stream", test_stream},
    {"json", test_json},
    {"json_sax", test_json_sax},
    {"eventloop", test_eventloop},
    {"stack", test_stack},
    {"queue", test_queue},
    {"lfqueue", test_lfqueue},
    {"set", test_set},
    {"deque", test_deque},
    {"iterator", test_iterator},
    {"map", test_map_interface},
    {"sequence", test_sequence},
    {"thread", test_thread},
    {"platform_utils", test_platform_utils},
    {"abi", test_abi},
    {"thread_safety", test_thread_safety},
    {"threadsafewrapper", test_threadsafewrapper},
    {"threadpool", test_threadpool},
    {"buffer", test_buffer},
    {"parallel_sort", test_parallel_sort},
    {"taskgraph", test_taskgraph},
    {"regex", test_regex},
    {"ebr", test_ebr},
    {"lfskiplist", test_lfskiplist},
    {"lfhashmap", test_lfhashmap},
    {"shm", test_shm},
};

static const int test_count = sizeof(test_registry) / sizeof(test_registry[0]);

/* Assertion failures abort the process via the macros, so a non-zero failed
 * count here only reflects future non-aborting assertions; still report it. */
static int print_summary(void)
{
    printf("--- Assertion summary: %d passed, %d failed, %d total ---\n",
           g_test_results.passed,
           g_test_results.failed,
           g_test_results.total);
    return g_test_results.failed > 0 ? 1 : 0;
}

static int run_all_tests(void)
{
    printf("=== Cobalt Unit Test Suite ===\n\n");
    for (int i = 0; i < test_count; i++) {
        printf("Testing %s...\n", test_registry[i].name);
        test_registry[i].func();
        printf("\n");
    }
    printf("=== All tests completed: %d registered ===\n", test_count);
    return print_summary();
}

static int run_filtered_test(const char *filter)
{
    for (int i = 0; i < test_count; i++) {
        if (strcmp(test_registry[i].name, filter) == 0) {
            printf("=== Cobalt Unit Test: %s ===\n\n", filter);
            test_registry[i].func();
            return print_summary();
        }
    }
    fprintf(stderr, "Error: Unknown test '%s'\n", filter);
    fprintf(stderr, "Available tests:\n");
    for (int i = 0; i < test_count; i++) {
        fprintf(stderr, "  %s\n", test_registry[i].name);
    }
    exit(1);
}

#ifdef _WIN32
/* Re-exec'd Windows IPC child role dispatcher (defined in tests/unit/test_shm.c).
 * The parent test process re-spawns itself with a `--shm-child <role> ...` argv
 * to run just the cross-process peer role, instead of the whole suite. */
int cobalt_test_shm_child_main(int argc, char **argv);
#endif

int main(int argc, char *argv[])
{
#ifdef _WIN32
    if (argc > 1 && strcmp(argv[1], "--shm-child") == 0) {
        return cobalt_test_shm_child_main(argc - 2, argv + 2);
    }
#endif
    if (argc > 1 && strcmp(argv[1], "--filter") == 0 && argc > 2) {
        return run_filtered_test(argv[2]);
    }
    return run_all_tests();
}
