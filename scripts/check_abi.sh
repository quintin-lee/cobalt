#!/usr/bin/env bash
# Extract and verify Cobalt's exported ABI symbol surface.
#
# Usage:
#   scripts/check_abi.sh --lib <libcobalt.so|libcobalt.a> \
#       [--baseline <abi-snapshot.txt> | --write-baseline <file>]
#   scripts/check_abi.sh --self-test
#
# Exported symbols must use the cobalt_ prefix. If a baseline is supplied,
# removed or retyped symbols fail the check; new symbols are reported as a
# warning for ABI review.

set -euo pipefail
export LC_ALL=C

usage() {
    cat <<'USAGE'
Usage: scripts/check_abi.sh --lib LIB [--baseline FILE | --write-baseline FILE]
       scripts/check_abi.sh --self-test
USAGE
}

extract_symbols() {
    local lib="$1"
    local nm_args=(-g --defined-only)
    if [[ "$lib" == *.so || "$lib" == *.so.* || "$lib" == *.dylib ]]; then
        nm_args=(-D --defined-only)
    fi
    nm "${nm_args[@]}" "$lib" \
        | awk '$2 ~ /^[TDBRWV]$/ && $3 != "" {print $2, $3}' \
        | sort -u
}

# compare_symbols <baseline> <current>
# Returns 1 when any baseline symbol is removed or changes type.
compare_symbols() {
    local baseline="$1"
    local current="$2"
    local removed added
    removed="$(comm -23 "$baseline" "$current")"
    added="$(comm -13 "$baseline" "$current")"
    if [ -n "$removed" ]; then
        echo "ERROR: Removed or retyped cobalt_* symbols are ABI-breaking:" >&2
        printf '%s\n' "$removed" >&2
        return 1
    fi
    if [ -n "$added" ]; then
        echo "WARNING: New cobalt_* symbols added (review for ABI stability):" >&2
        printf '%s\n' "$added" >&2
    else
        echo "ABI stable: no symbol changes."
    fi
    return 0
}

self_test() {
    local tmp rc=0
    tmp="$(mktemp -d)"
    trap 'rm -rf "$tmp"' RETURN
    printf 'T cobalt_keep\nT cobalt_removed\n' > "$tmp/base.txt"
    printf 'T cobalt_keep\n' > "$tmp/current.txt"

    if compare_symbols "$tmp/base.txt" "$tmp/current.txt" >/dev/null 2>&1; then
        echo "ERROR: self-test failed to detect a removed symbol" >&2
        rc=1
    fi

    printf 'T cobalt_keep\nT cobalt_removed\n' > "$tmp/current.txt"
    if ! compare_symbols "$tmp/base.txt" "$tmp/current.txt" >/dev/null 2>&1; then
        echo "ERROR: self-test rejected an unchanged symbol set" >&2
        rc=1
    fi

    printf 'T cobalt_keep\nT cobalt_removed\nT cobalt_added\n' > "$tmp/current.txt"
    if ! compare_symbols "$tmp/base.txt" "$tmp/current.txt" >/dev/null 2>&1; then
        echo "ERROR: self-test rejected an additive symbol change" >&2
        rc=1
    fi

    if [ "$rc" -eq 0 ]; then
        echo "ABI checker self-test passed."
    fi
    return "$rc"
}

LIB=""
BASELINE=""
WRITE_BASELINE=""
RUN_SELF_TEST=0

while [ $# -gt 0 ]; do
    case "$1" in
        --lib) LIB="$2"; shift 2 ;;
        --baseline) BASELINE="$2"; shift 2 ;;
        --write-baseline) WRITE_BASELINE="$2"; shift 2 ;;
        --self-test) RUN_SELF_TEST=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "check_abi.sh: unknown argument: $1" >&2; usage >&2; exit 2 ;;
    esac
done

if [ "$RUN_SELF_TEST" -eq 1 ]; then
    self_test
    exit $?
fi

if [ -z "$LIB" ]; then
    echo "ERROR: --lib is required" >&2
    usage >&2
    exit 2
fi
if [ ! -f "$LIB" ]; then
    echo "ERROR: library not found: $LIB" >&2
    exit 1
fi

all="$(extract_symbols "$LIB")"
bad="$(printf '%s\n' "$all" | awk 'NF == 2 && $2 !~ /^cobalt_/')"
if [ -n "$bad" ]; then
    echo "ERROR: Exported global symbols without cobalt_ prefix:" >&2
    printf '%s\n' "$bad" >&2
    exit 1
fi
cobalt_symbols="$(printf '%s\n' "$all" | awk 'NF == 2 && $2 ~ /^cobalt_/' | sort -u)"
count="$(printf '%s\n' "$cobalt_symbols" | grep -c . || true)"
if [ "$count" -eq 0 ]; then
    echo "ERROR: no cobalt_* symbols exported by $LIB" >&2
    exit 1
fi

if [ -n "$WRITE_BASELINE" ]; then
    mkdir -p "$(dirname "$WRITE_BASELINE")"
    printf '%s\n' "$cobalt_symbols" > "$WRITE_BASELINE"
    echo "Wrote $count ABI symbols to $WRITE_BASELINE"
    exit 0
fi

if [ -n "$BASELINE" ]; then
    if [ ! -f "$BASELINE" ]; then
        echo "ERROR: ABI baseline not found: $BASELINE" >&2
        exit 1
    fi
    tmp_current="$(mktemp)"
    trap 'rm -f "$tmp_current"' EXIT
    printf '%s\n' "$cobalt_symbols" > "$tmp_current"
    compare_symbols "$BASELINE" "$tmp_current"
fi
echo "Exported cobalt_* symbols: $count ($LIB)"
