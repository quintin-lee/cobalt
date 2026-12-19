# Test executable
# Auto-discover unit tests
file(GLOB UNIT_TESTS "unit/test_*.c")

add_executable(cobalt_test
    test_runner.c
    ${UNIT_TESTS}
)

target_include_directories(cobalt_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/tests
)
target_link_libraries(cobalt_test cobalt)


# On Unix, link pthread for atomic thread-safety tests
if(UNIX)
    target_link_libraries(cobalt_test pthread)
endif()

# Register with CTest (done in main CMakeLists.txt)

# Add individual test cases for CTest verification
add_test(NAME test_platform COMMAND cobalt_test --filter platform)
add_test(NAME test_atomic COMMAND cobalt_test --filter atomic)
add_test(NAME test_allocator COMMAND cobalt_test --filter allocator)
add_test(NAME test_arena COMMAND cobalt_test --filter arena)
add_test(NAME test_pool COMMAND cobalt_test --filter pool)
add_test(NAME test_slab COMMAND cobalt_test --filter slab)
add_test(NAME test_error COMMAND cobalt_test --filter error)
add_test(NAME test_error_stack COMMAND cobalt_test --filter error_stack)
add_test(NAME test_logger COMMAND cobalt_test --filter logger)
add_test(NAME test_object COMMAND cobalt_test --filter object)
add_test(NAME test_class COMMAND cobalt_test --filter class)
add_test(NAME test_interface COMMAND cobalt_test --filter interface)
add_test(NAME test_vector COMMAND cobalt_test --filter vector)
add_test(NAME test_list COMMAND cobalt_test --filter list)
add_test(NAME test_hashmap COMMAND cobalt_test --filter hashmap)
add_test(NAME test_treemap COMMAND cobalt_test --filter treemap)
add_test(NAME test_string COMMAND cobalt_test --filter string)
add_test(NAME test_functional COMMAND cobalt_test --filter functional)
add_test(NAME test_stream COMMAND cobalt_test --filter stream)
add_test(NAME test_sort COMMAND cobalt_test --filter sort)
add_test(NAME test_json COMMAND cobalt_test --filter json)
add_test(NAME test_json_sax COMMAND cobalt_test --filter json_sax)
if(NOT WIN32)
add_test(NAME test_eventloop COMMAND cobalt_test --filter eventloop)
endif()
add_test(NAME test_stack COMMAND cobalt_test --filter stack)
add_test(NAME test_queue COMMAND cobalt_test --filter queue)
add_test(NAME test_lfqueue COMMAND cobalt_test --filter lfqueue)
add_test(NAME test_set COMMAND cobalt_test --filter set)
add_test(NAME test_deque COMMAND cobalt_test --filter deque)
add_test(NAME test_sequence COMMAND cobalt_test --filter sequence)
add_test(NAME test_iterator COMMAND cobalt_test --filter iterator)
add_test(NAME test_map COMMAND cobalt_test --filter map)
add_test(NAME test_thread COMMAND cobalt_test --filter thread)
add_test(NAME test_platform_utils COMMAND cobalt_test --filter platform_utils)
add_test(NAME test_abi COMMAND cobalt_test --filter abi)
add_test(NAME test_allocator_inject COMMAND cobalt_test --filter allocator_inject)
# Set LSAN suppressions for ASan builds
if(EXISTS ${CMAKE_BINARY_DIR}/lsan.suppress)
    set_tests_properties(test_allocator_inject PROPERTIES
        ENVIRONMENT "LSAN_OPTIONS=suppressions=${CMAKE_BINARY_DIR}/lsan.suppress"
    )
endif()
add_test(NAME test_thread_safety COMMAND cobalt_test --filter thread_safety)
add_test(NAME test_threadsafewrapper COMMAND cobalt_test --filter threadsafewrapper)
add_test(NAME test_threadpool COMMAND cobalt_test --filter threadpool)
add_test(NAME test_buffer COMMAND cobalt_test --filter buffer)
add_test(NAME test_parallel_sort COMMAND cobalt_test --filter parallel_sort)
add_test(NAME test_taskgraph COMMAND cobalt_test --filter taskgraph)
add_test(NAME test_regex COMMAND cobalt_test --filter regex)
add_test(NAME test_ebr COMMAND cobalt_test --filter ebr)
add_test(NAME test_lfskiplist COMMAND cobalt_test --filter lfskiplist)
# test_lfskiplist runs a 4-thread lock-free concurrency stress on the skiplist.
# A rare EBR TLS-convoy (pthread_key destructor -> ebr_unregister -> ebr_sync
# spin) intermittently stalls this test under loaded CI runners (observed 120s
# ctest timeout on build(Debug, clang), runs 48990782866/48993693110; passes on
# re-run and locally in ~0.03s). This is a pre-existing latent flake unrelated
# to recent changes. NOTE: ctest has no per-test retry property (RETRY_COUNT
# does not exist — verified against ctest 4.5 and CMake sources); transient
# failures are absorbed at the workflow level with `--repeat until-pass:2`
# (a persistently failing test still fails the gate on its second attempt).
add_test(NAME test_lfhashmap COMMAND cobalt_test --filter lfhashmap)
add_test(NAME test_shm COMMAND cobalt_test --filter shm)

# Benchmarks
add_executable(benchmark_hashmap benchmark/benchmark_hashmap.c)
target_link_libraries(benchmark_hashmap cobalt)

add_executable(benchmark_vector benchmark/benchmark_vector.c)
target_link_libraries(benchmark_vector cobalt)

add_executable(benchmark_set benchmark/benchmark_set.c)
add_executable(benchmark_set_map benchmark/benchmark_set_map.c)
target_link_libraries(benchmark_set_map cobalt)
target_link_libraries(benchmark_set cobalt)

add_executable(benchmark_deque benchmark/benchmark_deque.c)
target_link_libraries(benchmark_deque cobalt)

add_executable(benchmark_treemap benchmark/benchmark_treemap.c)
add_executable(benchmark_map benchmark/benchmark_map.c)
target_link_libraries(benchmark_map cobalt)
target_link_libraries(benchmark_treemap cobalt)

add_executable(benchmark_threadsafewrapper benchmark/benchmark_threadsafewrapper.c)
target_link_libraries(benchmark_threadsafewrapper cobalt pthread m)

add_executable(benchmark_lfqueue benchmark/benchmark_lfqueue.c)
target_link_libraries(benchmark_lfqueue cobalt pthread m)

add_executable(benchmark_json benchmark/benchmark_json.c)
target_link_libraries(benchmark_json cobalt m)

add_executable(benchmark_sort benchmark/benchmark_sort.c)
target_link_libraries(benchmark_sort cobalt m)

add_executable(benchmark_threadpool benchmark/benchmark_threadpool.c)
target_link_libraries(benchmark_threadpool cobalt pthread m)

add_executable(benchmark_eventloop benchmark/benchmark_eventloop.c)
target_link_libraries(benchmark_eventloop cobalt pthread m)

# Register benchmarks with CTest
add_test(NAME bench_vector COMMAND benchmark_vector
         PASS_REGULAR_EXPRESSION "Benchmark completed")
add_test(NAME bench_hashmap COMMAND benchmark_hashmap
         PASS_REGULAR_EXPRESSION "Benchmark completed")
add_test(NAME bench_treemap COMMAND benchmark_treemap
         PASS_REGULAR_EXPRESSION "Benchmark completed")
add_test(NAME bench_set COMMAND benchmark_set
         PASS_REGULAR_EXPRESSION "Benchmark completed")
add_test(NAME bench_deque COMMAND benchmark_deque
         PASS_REGULAR_EXPRESSION "Benchmark completed")
add_test(NAME bench_threadsafewrapper COMMAND benchmark_threadsafewrapper
         PASS_REGULAR_EXPRESSION "Benchmark suite complete")
add_test(NAME bench_lfqueue COMMAND benchmark_lfqueue
         PASS_REGULAR_EXPRESSION "Benchmark completed")
add_test(NAME bench_json COMMAND benchmark_json
         PASS_REGULAR_EXPRESSION "Benchmark completed")
add_test(NAME bench_sort COMMAND benchmark_sort
         PASS_REGULAR_EXPRESSION "Benchmark completed")
add_test(NAME bench_threadpool COMMAND benchmark_threadpool
         PASS_REGULAR_EXPRESSION "Benchmark completed")
add_test(NAME bench_eventloop COMMAND benchmark_eventloop
         PASS_REGULAR_EXPRESSION "Benchmark completed")

add_executable(benchmark_parallel_sort benchmark/benchmark_parallel_sort.c)
target_link_libraries(benchmark_parallel_sort cobalt pthread m)
add_test(NAME bench_parallel_sort COMMAND benchmark_parallel_sort
         PASS_REGULAR_EXPRESSION "Benchmark completed")

add_executable(benchmark_taskgraph benchmark/benchmark_taskgraph.c)
target_link_libraries(benchmark_taskgraph cobalt pthread m)
add_test(NAME bench_taskgraph COMMAND benchmark_taskgraph
         PASS_REGULAR_EXPRESSION "Benchmark completed")

add_executable(benchmark_regex benchmark/benchmark_regex.c)
target_link_libraries(benchmark_regex cobalt pthread m)
add_test(NAME bench_regex COMMAND benchmark_regex
         PASS_REGULAR_EXPRESSION "Benchmark completed")

add_executable(benchmark_lfskiplist benchmark/benchmark_lfskiplist.c)
target_link_libraries(benchmark_lfskiplist cobalt pthread m)
add_test(NAME bench_lfskiplist COMMAND benchmark_lfskiplist
         PASS_REGULAR_EXPRESSION "Benchmark completed")

add_executable(benchmark_lfhashmap benchmark/benchmark_lfhashmap.c)
target_link_libraries(benchmark_lfhashmap cobalt pthread m)
add_test(NAME bench_lfhashmap COMMAND benchmark_lfhashmap
         PASS_REGULAR_EXPRESSION "All Lock-Free Hashmap benchmarks finished successfully")

add_executable(benchmark_shm benchmark/benchmark_shm.c)
target_link_libraries(benchmark_shm cobalt pthread m)
add_test(NAME bench_shm COMMAND benchmark_shm
         PASS_REGULAR_EXPRESSION "Benchmark completed")
# bench_shm pushes ~1.1M shared-memory messages (incl. 1M 64-byte throughput
# msgs). Under the unoptimized MinGW Debug build on the windows runner it
# exceeds the workflow's 120s ctest timeout (observed on run 48993693110;
# windows-Release finishes in ~44s). A per-test TIMEOUT property takes
# precedence over the CLI --timeout (verified on ctest 4.5), so give this
# benchmark headroom without weakening the global 120s guardrail for the
# other tests. The dedicated Linux `bench` job remains the baseline-gated
# benchmark run (bench_shm is not baseline-compared there).
set_tests_properties(bench_shm PROPERTIES TIMEOUT 600)

# Unified benchmark runner
add_executable(bench_runner benchmark/bench_runner.c)
target_link_libraries(bench_runner cobalt pthread m)

add_test(NAME bench_runner COMMAND bench_runner
         PASS_REGULAR_EXPRESSION "Benchmark suite complete")

# Research harnesses (out-of-circuit: not registered in ctest, not run in CI)
if(COBALT_BUILD_RESEARCH)
    add_executable(bench_shm_scaling research/bench_shm_scaling.c)
    target_link_libraries(bench_shm_scaling cobalt)
    if(UNIX)
        target_link_libraries(bench_shm_scaling pthread m)
    endif()

    add_executable(reclaim_compare research/reclaim_compare.c research/reclaim_compare_backends.c)
    target_link_libraries(reclaim_compare cobalt)
    if(UNIX)
        target_link_libraries(reclaim_compare pthread m)
    endif()
endif()

# Fuzz harnesses (opt-in research tool: not registered in ctest, not run in CI;
# ASan+UBSan instrumented; standalone chaos mains read tests/fuzz/seeds/)
if(COBALT_BUILD_FUZZ)
    foreach(_fuzz_target fuzz_json_dom fuzz_json_sax fuzz_regex)
        add_executable(${_fuzz_target} fuzz/${_fuzz_target}.c)
        target_include_directories(${_fuzz_target} PRIVATE
                                   ${CMAKE_SOURCE_DIR}/include
                                   ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(${_fuzz_target} cobalt)
        if(UNIX)
            target_link_libraries(${_fuzz_target} pthread m)
        endif()
        if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
            target_compile_options(${_fuzz_target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(${_fuzz_target} PRIVATE -fsanitize=address,undefined)
        endif()
    endforeach()
endif()
