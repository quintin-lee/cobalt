# P2-A Findings: Fuzz Hardening Results (JSON DOM / JSON SAX / regex)

Date: 2026-12-12
Task: Roadmap Task 6 — P2-A, fuzz-discipline hardening for the JSON and
regex pipelines.
Harnesses: `tests/fuzz/fuzz_json_dom.c`, `fuzz_json_sax.c`, `fuzz_regex.c`
(+ shared standalone driver `tests/fuzz/fuzz_chaos.h`)
Build: `cmake -S . -B build-fuzz -DCMAKE_BUILD_TYPE=Debug
-DCOBALT_BUILD_FUZZ=ON` — targets are ASan+UBSan-instrumented
(`-fsanitize=address,undefined -fno-omit-frame-pointer`), opt-in, and are
not registered in ctest or run in CI.
Seeds: `tests/fuzz/seeds/{json_dom,json_sax,regex}/` — 18 / 18 / 48 files
(≥ 10 per pipeline, extracted from `tests/unit/test_json*.c` and
`test_regex.c` plus known-malformed variants: dangling brackets, bad
escapes, inverted ranges, undefined backrefs, dangling quantifiers).

## Design

- Each target defines `LLVMFuzzerTestOneInput(data, size)` — usable
  verbatim under a real libFuzzer build (`-DCOBALT_FUZZ_LIBFUZZER
  -fsanitize=fuzzer`); without that macro each file compiles a standalone
  `main` with two modes:
  - `fuzz_<t> FILE...` — run the target on each whole file;
  - `fuzz_<t> --chaos N` — N deterministic mutations of the seed corpus.
- Chaos mode (the plan's "20-bit bit-flip"): iteration *i* picks a seed
  with a deterministic LCG (base seed `0x9E3779B9 + i`) and flips up to
  20 random bit positions. The iteration index fully determines the
  mutant, so any crash is reproducible by re-running with the same N.
- Per-target semantics:
  - **json_dom**: parse → serialize → re-parse → re-serialize; asserts the
    round trip is a fixed point (second serialization == first). A
    parse rejection is a *valid* outcome; a round-trip mismatch aborts.
  - **json_sax**: raw bytes passed length-bounded to
    `cobalt_json_sax_parse` (embedded NULs are first-class), minimal
    handler on the string/number event paths; any error code is valid.
  - **regex**: first input half = pattern, second half = text; compile,
    then `search` + `match_exact` with a full capture array; results must
    be in {0,1,-1} and `capture_count ≤ 16`, else abort. Reaching both
    the stack fast path and the bytecode path happens as mutated halves
    grow past the fast-path threshold.
- Discipline (per the plan): a target may reject input, but must never
  crash or hang. The chaos driver prints the iteration count on
  completion; a crash kills the process and the last printed index is the
  repro point.

## Results — `--chaos 1000000` × 3 pipelines (2026-12-12, 8-CPU host)

| pipeline | seeds | iterations | wall s | crashes |
|----------|-------|------------|--------|---------|
| fuzz_json_dom | 18 | 1,000,000 | 12.2 | 0 |
| fuzz_json_sax | 18 | 1,000,000 | 10.7 | 0 |
| fuzz_regex    | 48 | 1,000,000 | 17.3 | 0 |

**Verdict: PASS** (0 crashes across 3,000,000 mutations under ASan+UBSan;
logs `/tmp/opencode/t6-chaos-{json_dom,json_sax,regex}.log`).
All three also pass on every individual valid seed file.

## Caveats

1. Bit-flip chaos is a bounded stand-in for a structural fuzzer:
   20-bit mutations mostly stay near the seed's grammar, so deep state
   (e.g. 128-level SAX nesting, quantifier-storm edge cases) is covered
   only insofar as bit flips reach it. For ongoing coverage, compile any
   target with `-DCOBALT_FUZZ_LIBFUZZER` and hand it to
   `clang -fsanitize=fuzzer -fsanitize=fuzzer-no-link fuzz_<t>.c
   fuzz_chaos.h-lib ...` (the entry point is already
   libFuzzer-shaped).
2. The Debug+ASan wall times above (~12–17 s / 1M) are the pacing basis
   for the 72 h commands; a Release+ASan run would go faster.
3. 1M iterations is the plan's local budget; the 72 h long-run is left
   to the maintainer (commands below).

## 72-hour long-run commands (maintainer)

From the repository root (the chaos driver reads
`tests/fuzz/seeds/<pipeline>/` relative to cwd):

```bash
cmake -S . -B build-fuzz -DCMAKE_BUILD_TYPE=Debug -DCOBALT_BUILD_FUZZ=ON
cmake --build build-fuzz -j4

# 72 h ≈ 259,200 s; per-pipeline iteration counts from the measured rates
./build-fuzz/tests/fuzz_json_dom --chaos 21000000   # ~12.2 s / 1M
./build-fuzz/tests/fuzz_json_sax --chaos 24000000   # ~10.7 s / 1M
./build-fuzz/tests/fuzz_regex    --chaos 15000000   # ~17.3 s / 1M
```

Uniform-budget variant: `--chaos 15000000` on all three (≈ 72 h total
per pipeline, paced to the slowest).
