cmake_minimum_required(VERSION 3.14)
project(Cobalt VERSION 2.8.0 LANGUAGES C)

include(GNUInstallDirs)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Generate compile_commands.json for clang-tidy/clang-format
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Strict warning policy for CI and local development
option(COBALT_STRICT_WARNINGS "Enable -Wall -Wextra -Werror" ON)
if(COBALT_STRICT_WARNINGS)
    add_compile_options(-Wall -Wextra -Werror)
endif()

# Memory-safety hardening for checked (Debug) builds. Stack canaries add a
# prologue/epilogue check to functions with local arrays, which is measurable
# on benchmark hot paths, so they are deliberately excluded from optimised
# builds to keep the CI performance gate (<5% regression) meaningful.
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    add_compile_options($<$<CONFIG:Debug>:-fstack-protector-strong>
                        $<$<CONFIG:Debug>:-fno-strict-overflow>)
endif()

# Optional UBSan trap mode: aborts on the first UB instead of printing and
# continuing, which makes it usable as a fast CI gate.
if(COBALT_ENABLE_UBSAN)
    add_compile_options(-fsanitize=undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=undefined)
endif()

# Fuzz builds instrument the library as well as the harness targets, otherwise
# ASan/UBSan would only observe accesses performed by the harness code.
if(COBALT_BUILD_FUZZ AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
endif()

# Options
option(COBALT_BUILD_TESTS "Build tests" ON)
option(COBALT_BUILD_EXAMPLES "Build examples" ON)
option(COBALT_RUN_TIDY "Run clang-tidy checks" ON)
option(COBALT_RUN_FORMAT "Run clang-format checks" ON)
option(COBALT_BUILD_COVERAGE "Build with coverage instrumentation" OFF)
option(COBALT_COVERAGE_THRESHOLD "Minimum coverage percentage to pass (0 = no check)" 80)
option(COBALT_RUN_ASAN "Build with AddressSanitizer" OFF)
option(COBALT_RUN_TSAN "Build with ThreadSanitizer" OFF)
option(COBALT_ENABLE_UBSAN "Build with UBSan and trap on the first undefined behavior" OFF)
option(COBALT_BUILD_RESEARCH "Build research harnesses (tests/research, not in ctest/CI)" OFF)
option(COBALT_BUILD_FUZZ "Build fuzz harnesses (tests/fuzz, ASan+UBSan, not in ctest/CI)" OFF)

# ASAN build flags
if(COBALT_RUN_ASAN)
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -fsanitize=address -fno-omit-frame-pointer -g")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -fsanitize=address")
endif()

# TSAN build flags
if(COBALT_RUN_TSAN)
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -fsanitize=thread -fno-omit-frame-pointer -g")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -fsanitize=thread")
endif()

# Copy lsan.suppress to build dir for ASan tests
if(EXISTS ${CMAKE_SOURCE_DIR}/lsan.suppress)
    configure_file(
        ${CMAKE_SOURCE_DIR}/lsan.suppress
        ${CMAKE_BINARY_DIR}/lsan.suppress
        COPYONLY
    )
endif()

# Coverage build flags
if(COBALT_BUILD_COVERAGE)
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} --coverage -O0 -g")
    elseif(CMAKE_C_COMPILER_ID MATCHES "Clang")
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -fprofile-instr-generate -fcoverage-mapping -O0 -g")
    endif()
endif()

# clang-tidy & clang-format tools
find_program(CLANG_TIDY_EXECUTABLE clang-tidy)
find_program(CLANG_FORMAT_EXECUTABLE clang-format)

# Source files for format/tidy (exclude build/ and tests/)
file(GLOB_RECURSE ALL_SRC_FILES CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/src/*.c
    ${CMAKE_SOURCE_DIR}/include/**/*.h
)

# Source files
set(SOURCES
    src/platform/platform.c
    src/platform/atomic.c
    src/platform/thread.c
    src/platform/shm.c
    src/platform/notifier.c
    src/platform/debug_assert.c
    src/memory/allocator.c
    src/memory/arena.c
    src/memory/pool.c
    src/memory/slab.c
    src/memory/ebr.c
    src/memory/checking_allocator.c
    src/runtime/error.c
    src/runtime/error_stack.c
    src/runtime/logger.c
    src/core/object.c
    src/core/class.c
    src/core/interface.c
    src/container/vector.c
    src/container/list.c
    src/container/hashmap.c
    src/container/treemap.c
    src/container/treemap_map.c
    src/container/stack.c
    src/container/queue.c
    src/container/lfqueue.c
    src/container/lfskiplist.c
    src/container/lfhashmap.c
    src/container/lfhashmap_iter.c
    src/container/set.c
    src/container/deque.c
    src/container/threadsafewrapper.c
    src/container/threadsafewrapper_seq.c
    src/container/threadsafewrapper_misc.c
    src/container/buffer.c
    src/container/shm_ring.c
    src/algorithm/sort.c
    src/algorithm/functional.c
    src/algorithm/stream.c
    src/algorithm/regex.c
    src/algorithm/regex_parse.c
    src/algorithm/regex_vm.c
    src/module/json.c
    src/module/json_parse.c
    src/module/json_serialize.c
    src/module/json_sax.c
    src/module/json_sax_lex.c
    src/module/eventloop.c
    src/module/eventloop_signal.c
    src/module/eventloop_timer.c
    src/module/eventloop_platform.c
    src/module/eventloop_stream.c
    src/module/threadpool.c
    src/module/threadpool_chase_lev.c
    src/module/parallel_sort.c
    src/module/taskgraph.c
    src/module/shm_channel.c
    src/module/shm_channel_eventloop.c
    src/interface/iterator.c
    src/interface/map.c
    src/interface/sequence.c
    src/utils/string.c
    src/utils/benchmark.c
)

# Main library
add_library(cobalt ${SOURCES})
# COBALT_DEBUG activates the runtime checks in debug_assert.h. It is PUBLIC so
# tests and examples inherit the same checking level as the library itself.
target_compile_definitions(cobalt PUBLIC $<$<CONFIG:Debug>:COBALT_DEBUG>)
set_target_properties(cobalt PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
)
if(BUILD_SHARED_LIBS AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND EXISTS "${CMAKE_SOURCE_DIR}/cobalt.map")
    target_link_options(cobalt PRIVATE "-Wl,--version-script=${CMAKE_SOURCE_DIR}/cobalt.map")
endif()

target_include_directories(cobalt PUBLIC
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

if(NOT WIN32)
    set(THREADS_PREFER_PTHREAD_FLAG ON)
    find_package(Threads REQUIRED)
    target_link_libraries(cobalt PUBLIC Threads::Threads m)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_libraries(cobalt PUBLIC rt)
endif()
set(COBALT_NEEDS_THREADS OFF)
if(NOT WIN32)
    set(COBALT_NEEDS_THREADS ON)
endif()
if(WIN32)
    set(COBALT_PC_LIBS "")
elseif(APPLE)
    set(COBALT_PC_LIBS "-pthread -lm")
else()
    set(COBALT_PC_LIBS "-pthread -lm -lrt")
endif()

# Tests
if(COBALT_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# Export pkg-config
configure_file(
    ${CMAKE_SOURCE_DIR}/cmake/cobalt.pc.in
    ${CMAKE_BINARY_DIR}/cobalt.pc
    @ONLY
)
install(FILES ${CMAKE_BINARY_DIR}/cobalt.pc DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)

# Export CMake package config and targets
include(CMakePackageConfigHelpers)
set(COBALT_CONFIG_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/Cobalt")
configure_package_config_file(
    ${CMAKE_SOURCE_DIR}/cmake/cobaltConfig.cmake.in
    ${CMAKE_BINARY_DIR}/CobaltConfig.cmake
    INSTALL_DESTINATION ${COBALT_CONFIG_INSTALL_DIR}
)
write_basic_package_version_file(
    ${CMAKE_BINARY_DIR}/CobaltConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(FILES
    ${CMAKE_BINARY_DIR}/CobaltConfig.cmake
    ${CMAKE_BINARY_DIR}/CobaltConfigVersion.cmake
    DESTINATION ${COBALT_CONFIG_INSTALL_DIR}
)
install(EXPORT CobaltTargets
    FILE CobaltTargets.cmake
    NAMESPACE Cobalt::
    DESTINATION ${COBALT_CONFIG_INSTALL_DIR}
)

# Install headers
install(DIRECTORY include/cobalt DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

# Install library
install(TARGETS cobalt
    EXPORT CobaltTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

# Examples
if(COBALT_BUILD_EXAMPLES)
    add_executable(examples_basic_usage examples/basic_usage.c)
    target_link_libraries(examples_basic_usage cobalt)

add_executable(examples_object_oriented examples/object_oriented.c)
target_link_libraries(examples_object_oriented cobalt)

add_executable(examples_memory_management examples/memory_management.c)
target_link_libraries(examples_memory_management cobalt)

add_executable(examples_containers_demo examples/containers_demo.c)
target_link_libraries(examples_containers_demo cobalt)

if(NOT WIN32)
add_executable(examples_advanced_usage examples/advanced_usage.c)
target_link_libraries(examples_advanced_usage cobalt)
if(UNIX)
    target_link_libraries(examples_advanced_usage pthread)
endif()

# Additional example programs from docs/EXAMPLES
add_executable(examples_hello_world examples/hello_world.c)
target_link_libraries(examples_hello_world cobalt)

add_executable(examples_vector_demo examples/vector_demo.c)
target_link_libraries(examples_vector_demo cobalt)

add_executable(examples_hashmap_demo examples/hashmap_demo.c)
add_executable(examples_map_demo examples/map_demo.c)
target_link_libraries(examples_map_demo cobalt)
target_link_libraries(examples_hashmap_demo cobalt)

add_executable(examples_arena_allocator examples/arena_allocator.c)
target_link_libraries(examples_arena_allocator cobalt)

add_executable(examples_class_hierarchy examples/class_hierarchy.c)
target_link_libraries(examples_class_hierarchy cobalt)

add_executable(examples_sort_example examples/sort_example.c)
target_link_libraries(examples_sort_example cobalt)

add_executable(examples_json_example examples/json_example.c)
target_link_libraries(examples_json_example cobalt)

add_executable(examples_refcount_demo examples/refcount_demo.c)
target_link_libraries(examples_refcount_demo cobalt pthread)

add_executable(examples_simple_server examples/simple_server.c)

add_executable(examples_error_stack_demo examples/error_stack_demo.c)
target_link_libraries(examples_error_stack_demo cobalt)

add_executable(examples_concurrent_demo examples/concurrent_demo.c)
target_link_libraries(examples_concurrent_demo cobalt pthread)
target_link_libraries(examples_simple_server cobalt)
endif()
endif()

# ============================================================
# clang-tidy & clang-format integration
# ============================================================
if(CLANG_TIDY_EXECUTABLE)
    add_custom_target(tidy
        COMMAND ${CLANG_TIDY_EXECUTABLE}
            -p ${CMAKE_BINARY_DIR}
            --config-file=${CMAKE_SOURCE_DIR}/.clang-tidy
            ${ALL_SRC_FILES}
        DEPENDS ${ALL_SRC_FILES}
        COMMENT "Running clang-tidy checks..."
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )

    # Auto-run tidy after building cobalt library when requested
    if(COBALT_RUN_TIDY)
        add_custom_command(
            TARGET cobalt POST_BUILD
            COMMAND ${CLANG_TIDY_EXECUTABLE}
                -p ${CMAKE_BINARY_DIR}
                --config-file=${CMAKE_SOURCE_DIR}/.clang-tidy
                ${ALL_SRC_FILES}
            COMMENT "Running clang-tidy checks..."
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        )
    endif()
else()
    message(WARNING "clang-tidy not found. Install it or skip: cmake --build . --target tidy")
endif()

if(CLANG_FORMAT_EXECUTABLE)
    add_custom_target(format
        COMMAND ${CLANG_FORMAT_EXECUTABLE}
            --dry-run --Werror --style=file
            ${ALL_SRC_FILES}
        COMMENT "Running clang-format checks..."
    )

    add_custom_target(format-fix
        COMMAND ${CLANG_FORMAT_EXECUTABLE}
            --style=file -i
            ${ALL_SRC_FILES}
        COMMENT "Fixing code formatting..."
    )

    # Auto-run format check after building cobalt library (only when sources change)
    if(COBALT_RUN_FORMAT)
        add_custom_command(
            TARGET cobalt POST_BUILD
            COMMAND ${CLANG_FORMAT_EXECUTABLE} --dry-run --Werror --style=file ${ALL_SRC_FILES}
            COMMENT "Checking code formatting..."
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        )
    endif()
else()
    message(WARNING "clang-format not found. Install it or skip: cmake --build . --target format")
endif()

# Coverage target
add_custom_target(coverage
    COMMAND cmake --build . --parallel
    COMMAND ctest --output-on-failure
    COMMAND lcov --capture --directory . --output-file coverage.info --rc branch_coverage=1 --ignore-errors negative
    COMMAND genhtml coverage.info --output-directory coverage_report --rc branch_coverage=1 --ignore-errors deprecated
    DEPENDS cobalt cobalt_test
    COMMENT "Building, running tests, and generating coverage report..."
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
)
# Also generate a summary to stdout
add_custom_target(coverage-summary
    COMMAND cmake --build . --parallel
    COMMAND ctest --output-on-failure
    COMMAND lcov --capture --directory . --rc branch_coverage=1 -o coverage.info --ignore-errors negative
    COMMAND genhtml coverage.info --output-directory coverage_report --rc branch_coverage=1 --ignore-errors deprecated
    COMMAND tail -5 coverage_report/index.html | grep -oE '[0-9]+\.[0-9]+%' || true
    DEPENDS cobalt cobalt_test
    COMMENT "Running coverage and printing summary..."
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
)
# Check coverage against threshold
add_custom_target(coverage-check
    COMMAND cmake --build . --parallel
    COMMAND ctest --output-on-failure
    COMMAND lcov --capture --directory . --rc branch_coverage=1 -o coverage.info --ignore-errors negative
    COMMAND ${CMAKE_SOURCE_DIR}/cmake/check_coverage.sh ${COBALT_COVERAGE_THRESHOLD}
    DEPENDS cobalt cobalt_test
    COMMENT "Running coverage and checking against threshold..."
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
)

# Convenience: run both tidy and format as a single check target
if(CLANG_TIDY_EXECUTABLE AND CLANG_FORMAT_EXECUTABLE)
    add_custom_target(check
        DEPENDS tidy format
        COMMENT "Running all static checks (clang-tidy + clang-format)..."
    )
elseif(CLANG_TIDY_EXECUTABLE)
    add_custom_target(check DEPENDS tidy)
elseif(CLANG_FORMAT_EXECUTABLE)
    add_custom_target(check DEPENDS format)
endif()

# Doxygen documentation
find_package(Doxygen)
if(DOXYGEN_FOUND)
    add_custom_target(docs
        COMMAND ${DOXYGEN_EXECUTABLE} ${CMAKE_SOURCE_DIR}/Doxyfile
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMENT "Generating API documentation with Doxygen..."
        VERBATIM
    )
endif()
