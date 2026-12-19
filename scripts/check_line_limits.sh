#!/usr/bin/env bash
# Enforce a maximum line count for every C source/header file in the repo.
#
# Usage: scripts/check_line_limits.sh [path ...]
#   Default paths: src include tests examples
# Environment:
#   COBALT_MAX_FILE_LINES   Maximum allowed lines per .c/.h file (default: 800)

set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MAX="${COBALT_MAX_FILE_LINES:-800}"

if ! [[ "$MAX" =~ ^[0-9]+$ ]] || [ "$MAX" -le 0 ]; then
    echo "ERROR: COBALT_MAX_FILE_LINES must be a positive integer (got '$MAX')" >&2
    exit 2
fi

if [ "$#" -gt 0 ]; then
    TARGETS=("$@")
else
    TARGETS=(src include tests examples)
fi

cd "$ROOT" || exit 1

status=0
violations=0
checked=0

while IFS= read -r -d '' file; do
    checked=$((checked + 1))
    lines="$(awk 'END { print NR }' "$file")"
    if [ "$lines" -gt "$MAX" ]; then
        printf '%s: %d lines (limit %d)\n' "${file#./}" "$lines" "$MAX" >&2
        violations=$((violations + 1))
        status=1
    fi
done < <(find "${TARGETS[@]}" -type f \( -name '*.c' -o -name '*.h' \) -print0 | sort -z)

if [ "$status" -ne 0 ]; then
    echo "ERROR: $violations file(s) exceed the $MAX-line limit" >&2
    exit 1
fi

echo "OK: $checked file(s) within the $MAX-line limit"
exit 0
