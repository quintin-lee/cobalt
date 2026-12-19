#!/usr/bin/env bash
# Cobalt verification helper: build, test, format, tidy, ABI, sanitizers, coverage, bench.
#
# Designed for low-noise agent use:
#   -q / --quiet   suppress tool output, print one PASS line per step
#   -qq / --silent print nothing on success (only failures + log tail)
# Full output of every step is always saved under .verify-logs/.

set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

QUIET=0
BUILD_DIR="build"
BUILD_TYPE="Debug"
COMPILER="${CC:-cc}"
JOBS="$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
FILTER=""
TIMEOUT="120"
REPEAT="none"
TAIL_LINES=40
LOG_DIR=".verify-logs"
WITH_BENCH=0
RECONFIGURE=0
COVERAGE_THRESHOLD="${COBALT_COVERAGE_THRESHOLD:-80}"
ACTIONS=()

usage() {
    cat <<'EOF'
Usage: scripts/verify.sh [options] [action ...]

Actions (default: check):
  configure   Configure the main build directory
  build       Configure (if needed) and build the main build directory
  test        Build if needed, run full ctest suite (bench excluded unless --with-bench)
  unit        Build if needed, run unit tests only (ctest -E '^bench')
  format      Run clang-format --dry-run --Werror on src/**/*.c and include/**/*.h
  lines       Enforce file line limit (default 800) on .c/.h under src/include/tests/examples
  tidy        Run clang-tidy (cmake --build <dir> --target tidy)
  abi         Build if needed; check exported symbol prefixes and count cobalt_* symbols
  asan        Configure/build/test with AddressSanitizer in build-asan
  ubsan       Configure/build/test with UBSan in build-ubsan
  tsan        Configure/build/test with ThreadSanitizer in build-tsan
  asanubsan   Configure/build/test with ASan+UBSan trap mode in build-asanubsan
  fuzz        Build fuzz harnesses and run seed corpora + chaos mutations
  valgrind    Run valgrind leak/error check on build/tests/cobalt_test
  coverage    Configure/build/test with coverage and enforce threshold (build-cov)
  bench       Build Release in build-bench and compare against committed baseline
  check       Fast local gate: lines + format + build + unit + abi

Options:
  -q, --quiet           Suppress command output; print one PASS line per step
  -qq, --silent         No output on success; failures print log tail and path
  -j, --jobs N          Parallel build jobs (default: CPU count)
  -B, --build-dir DIR   Main build directory (default: build)
  --build-type TYPE     Main build type: Debug|Release (default: Debug)
  --compiler CC         C compiler for fresh configure (default: $CC or cc)
  -R, --filter REGEX    ctest -R test filter
  --timeout SEC         ctest timeout (default: 120)
  --repeat MODE         ctest --repeat value (default: none; pass until-pass:2 to enable)
  --with-bench          Include benchmark ctests in test/unit/sanitizer runs
  --reconfigure         Force re-run cmake configure even if CMakeCache.txt exists
  --tail N              Lines of log to print on failure (default: 40)
  --log-dir DIR         Directory for full logs (default: .verify-logs)
  -h, --help            Show this help

Exit status: 0 if all requested actions pass, non-zero on first failure.
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        -q|--quiet) QUIET=1; shift ;;
        -qq|--silent) QUIET=2; shift ;;
        -j|--jobs) JOBS="$2"; shift 2 ;;
        -B|--build-dir) BUILD_DIR="$2"; shift 2 ;;
        --build-type) BUILD_TYPE="$2"; shift 2 ;;
        --compiler) COMPILER="$2"; shift 2 ;;
        -R|--filter) FILTER="$2"; shift 2 ;;
        --timeout) TIMEOUT="$2"; shift 2 ;;
        --repeat) REPEAT="$2"; shift 2 ;;
        --with-bench) WITH_BENCH=1; shift ;;
        --reconfigure) RECONFIGURE=1; shift ;;
        --tail) TAIL_LINES="$2"; shift 2 ;;
        --log-dir) LOG_DIR="$2"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        -*) echo "verify.sh: unknown option: $1" >&2; usage >&2; exit 2 ;;
        *) ACTIONS+=("$1"); shift ;;
    esac
done

[ "${#ACTIONS[@]}" -eq 0 ] && ACTIONS=(check)

mkdir -p "$LOG_DIR"
LOG_DIR="$(cd "$LOG_DIR" && pwd)"
find "$LOG_DIR" -maxdepth 1 -type f -name '*.log' -delete 2>/dev/null || true

STEP_INDEX=0
PASSED=0
FAILED=0
MAIN_BUILT=0

# log_exists <dir>  -> 0 if configured
log_exists() {
    [ -f "$1/CMakeCache.txt" ]
}

# run_step <name> <cmd...>
run_step() {
    local name="$1"
    shift
    STEP_INDEX=$((STEP_INDEX + 1))
    local safe log
    safe="$(printf '%s' "$name" | tr -c 'A-Za-z0-9._-' '_')"
    log="$LOG_DIR/$(printf '%02d' "$STEP_INDEX")-${safe}.log"
    local start=$SECONDS
    local rc=0

    if [ "$QUIET" -ge 1 ]; then
        "$@" >"$log" 2>&1 || rc=$?
    else
        "$@" 2>&1 | tee "$log"
        rc=${PIPESTATUS[0]}
    fi
    local dur=$((SECONDS - start))

    if [ "$rc" -ne 0 ]; then
        FAILED=1
        echo "FAIL $name (${dur}s, exit $rc) log: $log" >&2
        if [ -f "$log" ]; then
            local keylines
            keylines=$(grep -nEi \
                'error:|fatal error|CMake Error|undefined reference|collect2: error|assertion failed|runtime error|sanitizer|AddressSanitizer|UndefinedBehaviorSanitizer|LeakSanitizer|SUMMARY:|No tests were found|The following tests FAILED|Traceback|clang-format-violations' \
                "$log" | head -n 20 || true)
            if [ -n "$keylines" ]; then
                echo "----- key error lines ($name) -----" >&2
                printf '%s\n' "$keylines" >&2
                echo "----- end key error lines ($name) -----" >&2
            fi
            if [ "$TAIL_LINES" -gt 0 ]; then
                echo "----- last $TAIL_LINES lines ($name) -----" >&2
                tail -n "$TAIL_LINES" "$log" >&2
                echo "----- end ($name) -----" >&2
            fi
        fi
        exit "$rc"
    fi
    PASSED=$((PASSED + 1))
    if [ "$QUIET" -lt 2 ]; then
        echo "PASS $name (${dur}s)"
    fi
}

# ensure_configured <dir> <type> <compiler> [extra cmake args...]
ensure_configured() {
    local dir="$1" type="$2" comp="$3"
    shift 3
    if log_exists "$dir" && [ "$RECONFIGURE" -eq 0 ]; then
        return 0
    fi
    run_step "configure:${dir}" \
        cmake -S "$ROOT" -B "$dir" -DCMAKE_BUILD_TYPE="$type" -DCMAKE_C_COMPILER="$comp" "$@"
}

# ensure_built <dir> [extra cmake args...]
ensure_built() {
    local dir="$1"
    shift
    ensure_configured "$dir" "$BUILD_TYPE" "$COMPILER" "$@"
    run_step "build:${dir}" cmake --build "$dir" --parallel "$JOBS"
}

ctest_impl() {
    local dir="$1"
    shift
    local out rc
    out="$(ctest --test-dir "$dir" "$@" 2>&1)"
    rc=$?
    printf '%s\n' "$out"
    if [ "$rc" -ne 0 ]; then
        return "$rc"
    fi
    if printf '%s\n' "$out" | grep -q "No tests were found"; then
        echo "ERROR: ctest matched no tests (check -R/--filter)" >&2
        return 1
    fi
    return 0
}

# run_ctest <dir> <unit_only:0|1>
run_ctest() {
    local dir="$1" unit_only="$2"
    local args=(--output-on-failure --timeout "$TIMEOUT")
    if [ -n "$REPEAT" ] && [ "$REPEAT" != "none" ]; then
        args+=(--repeat "$REPEAT")
    fi
    if [ -n "$FILTER" ]; then
        args+=(-R "$FILTER")
    elif [ "$unit_only" -eq 1 ] || [ "$WITH_BENCH" -eq 0 ]; then
        args+=(-E '^bench')
    fi
    run_step "test:${dir}" ctest_impl "$dir" "${args[@]}"
}

abi_check_impl() {
    local dir="$1"
    local shared=""
    for candidate in "$dir"/libcobalt.so "$dir"/libcobalt.so.* "$dir"/libcobalt.dylib; do
        if [ -f "$candidate" ]; then
            shared="$candidate"
            break
        fi
    done
    if [ -n "$shared" ]; then
        if [ -f "$ROOT/.github/abi-snapshot.txt" ]; then
            "$ROOT/scripts/check_abi.sh" --lib "$shared" --baseline "$ROOT/.github/abi-snapshot.txt"
        else
            "$ROOT/scripts/check_abi.sh" --lib "$shared"
        fi
        return $?
    fi
    local lib="$dir/libcobalt.a"
    if [ ! -f "$lib" ]; then
        echo "ERROR: $lib not found"
        return 1
    fi
    local all bad count
    all="$(nm -g --defined-only "$lib" | awk '$2 ~ /^[TDBRWV]$/ {print $2, $3}' | sort -u)"
    bad="$(printf '%s\n' "$all" | awk 'NF == 2 && $2 !~ /^cobalt_/')"
    if [ -n "$bad" ]; then
        echo "ERROR: exported global symbols without cobalt_ prefix:"
        printf '%s\n' "$bad"
        return 1
    fi
    count="$(printf '%s\n' "$all" | grep -cE '^[TDBRWV] cobalt_' || true)"
    echo "exported cobalt_* symbols: $count"
}

# Mirror CMake's ALL_SRC_FILES glob: src/**/*.c and include/**/*.h
format_impl() {
    if ! clang-format --version >/dev/null 2>&1; then
        echo "ERROR: clang-format not found" >&2
        return 1
    fi
    local files=()
    while IFS= read -r f; do
        files+=("$f")
    done < <(find "$ROOT/src" "$ROOT/include" -type f \( -name '*.c' -o -name '*.h' \) | sort)
    [ "${#files[@]}" -gt 0 ] || return 0
    clang-format --dry-run --Werror --style=file "${files[@]}"
}

sanitizer_run() {
    local kind="$1"
    local dir="build-$kind"
    local comp="${SANITIZER_CC:-clang}"
    local opts=()
    local type="Debug"
    case "$kind" in
        asan) opts=(-DCOBALT_RUN_ASAN=ON) ;;
        ubsan) opts=(-DCMAKE_C_FLAGS="-fsanitize=undefined -g"
                     -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=undefined") ;;
        tsan) opts=(-DCOBALT_RUN_TSAN=ON) ;;
        asanubsan)
            opts=(-DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g"
                  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined")
            ;;
    esac
    ensure_configured "$dir" "$type" "$comp" \
        -DCOBALT_RUN_TIDY=OFF -DCOBALT_RUN_FORMAT=OFF "${opts[@]}"
    run_step "build:${dir}" cmake --build "$dir" --parallel "$JOBS"
    if [ "$kind" = "asan" ] || [ "$kind" = "asanubsan" ]; then
        ASAN_OPTIONS="detect_leaks=1:strict_string_checks=1:check_initialization_order=1" \
            run_ctest "$dir" 1
    else
        run_ctest "$dir" 1
    fi
}

do_fuzz() {
    local dir="build-fuzz"
    ensure_configured "$dir" "Debug" "${SANITIZER_CC:-clang}" \
        -DCOBALT_BUILD_FUZZ=ON -DCOBALT_RUN_TIDY=OFF -DCOBALT_RUN_FORMAT=OFF
    run_step "build:${dir}" cmake --build "$dir" --parallel "$JOBS"
    fuzz_impl() {
        local target
        # --chaos loads the committed seed corpus for each pipeline and then
        # applies deterministic bit-flip mutations (see tests/fuzz/fuzz_chaos.h).
        for target in fuzz_json_dom fuzz_json_sax fuzz_regex; do
            [ -x "$dir/tests/$target" ] || return 1
            "$dir/tests/$target" --chaos 2000 || return 1
        done
        return 0
    }
    run_step "fuzz" fuzz_impl
}

do_build() {
    if [ "$MAIN_BUILT" -eq 1 ] && [ "$RECONFIGURE" -eq 0 ]; then
        return 0
    fi
    ensure_configured "$BUILD_DIR" "$BUILD_TYPE" "$COMPILER"
    run_step "build" cmake --build "$BUILD_DIR" --parallel "$JOBS"
    MAIN_BUILT=1
}

do_test() {
    local unit_only="$1"
    do_build
    run_ctest "$BUILD_DIR" "$unit_only"
}

do_format() {
    run_step "format" format_impl
}

do_lines() {
    run_step "lines" "$ROOT/scripts/check_line_limits.sh"
}

do_tidy() {
    ensure_configured "$BUILD_DIR" "$BUILD_TYPE" "$COMPILER"
    run_step "tidy" cmake --build "$BUILD_DIR" --target tidy
}

do_abi() {
    do_build
    run_step "abi" abi_check_impl "$BUILD_DIR"
}

do_valgrind() {
    do_build
    run_step "valgrind" valgrind --leak-check=full --errors-for-leak-kinds=definite,indirect,possible \
        --error-exitcode=1 "$BUILD_DIR/tests/cobalt_test"
}

coverage_impl() {
    local dir="$1"
    (
        cd "$dir" || exit 1
        lcov --capture --directory . --rc branch_coverage=1 -o coverage.info \
            --ignore-errors negative >/dev/null 2>&1 || exit 1
        "$ROOT/cmake/check_coverage.sh" "$COVERAGE_THRESHOLD"
    )
}

do_coverage() {
    local dir="build-cov"
    ensure_configured "$dir" "Debug" "$COMPILER" -DCOBALT_BUILD_COVERAGE=ON
    run_step "build:${dir}" cmake --build "$dir" --parallel "$JOBS"
    run_ctest "$dir" 1
    run_step "coverage" coverage_impl "$dir"
}

do_bench() {
    local dir="build-bench"
    ensure_configured "$dir" "Release" "$COMPILER"
    run_step "build:${dir}" cmake --build "$dir" --parallel "$JOBS"
    mkdir -p .benchmarks
    bench_impl() {
        "$dir/tests/bench_runner" --json >.benchmarks/result.json || return 1
        python3 tests/benchmark/compare_bench.py tests/benchmark/baseline.json \
            .benchmarks/result.json
    }
    run_step "bench" bench_impl
}

do_check() {
    do_lines
    do_format
    do_build
    run_ctest "$BUILD_DIR" 1
    run_step "abi" abi_check_impl "$BUILD_DIR"
}

for action in "${ACTIONS[@]}"; do
    case "$action" in
        configure) ensure_configured "$BUILD_DIR" "$BUILD_TYPE" "$COMPILER" ;;
        build) do_build ;;
        test) do_test 0 ;;
        unit) do_test 1 ;;
        format) do_format ;;
        lines) do_lines ;;
        tidy) do_tidy ;;
        abi) do_abi ;;
        asan) sanitizer_run asan ;;
        ubsan) sanitizer_run ubsan ;;
        tsan) sanitizer_run tsan ;;
        asanubsan) sanitizer_run asanubsan ;;
        fuzz) do_fuzz ;;
        valgrind) do_valgrind ;;
        coverage) do_coverage ;;
        bench) do_bench ;;
        check) do_check ;;
        *) echo "verify.sh: unknown action: $action" >&2; usage >&2; exit 2 ;;
    esac
done

if [ "$QUIET" -lt 2 ]; then
    echo "OK: ${PASSED} step(s) passed [${ACTIONS[*]}]"
fi
exit 0
