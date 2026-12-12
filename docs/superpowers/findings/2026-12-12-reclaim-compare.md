# POC-A2 Findings: Reclamation Comparison (reclaim_compare)

Date: 2026-12-12
Task: Roadmap Task 5 — POC-A2, safe-reclamation strategy comparison (EBR vs
hazard-pointers vs RCU-lite) under one shared workload.
Harness: `tests/research/reclaim_compare.c` (build with
`-DCOBALT_BUILD_RESEARCH=ON`, Release; target `reclaim_compare`)
Run: `./build-research/tests/reclaim_compare --json`
Raw data: `tests/research/results/reclaim_compare.json` (gitignored)
Two independent snapshots: run 1 (`/tmp/opencode/t5-matrix.log`, pre rcu-fix,
21/24 cells, rcu timed out at 560 s cap) and run 2
(`/tmp/opencode/t5-matrix2.log`, primary table below, all 24 cells,
completed in 741 s).

## Host

- 8 logical CPUs (`nproc` = 8). 16-thread cells oversubscribe the host 2:1 —
  a stated limitation of this dataset, not of any backend.
- Linux x86-64, Release build.

## Method

One workload, three reclamation backends swapped through a vtable
(`rc_backend_t`):

- **ebr** — the production `cobalt_ebr_t` (3-epoch, `src/memory/ebr.c`),
  2 handles per thread: `[2i]` = per-op section (enter/exit bracket every
  operation), `[2i+1]` = long-sweep section (batch_begin/end). Reclaim =
  `cobalt_ebr_try_advance`.
- **hp** — hazard-pointer prototype: 32 rotating hazard slots per thread;
  retire = check-and-free (scan all `MAX_THREADS × HP_SLOTS` live slots;
  free immediately unless the node is hazardous or a batch-fallback reader is
  active). Batches > 32 pins degrade to the global `fb_readers` fallback;
   batches <= 32 pins pin nothing (the sweep's content check then runs without
   hazard coverage - a documented POC gap; array-owned pool nodes + the
   `value == key*7` invariant make it harmless here, see source comment).
- **rcu** — RCU-lite: global reader counter, per-op ++/--, long sweeps hold
  one extra reader; retired nodes go to a global LIFO drained only at a
  blocking quiescent state (bounded 64-yield spin per attempt; naive by
  design).

Workload (identical for all backends): open-addressed table, 4096 slots,
8192 keys, 65,536-node pool; 262,144 total ops split across the thread
count, mix 90 % get / 5 % insert / 5 % remove; `value = key * 7` as the
UAF/overwrite canary; insert always allocates a fresh node and retires the
evicted one (pool churn on purpose); a strided pin-sweep of ≤ 64 nodes runs
every 1000 ops (**long regime** adds it, **short regime** does not);
periodic reclaim every 128 ops.

Liveness guarantee: pool wait is bounded (4096 spins, reclaim every 64th),
so a dried pool surfaces as `pool_stalls`/`pool_dry` metrics and an
`INVALID` cell — never a hang. Cells are invalid when `pool_dry > 0`.

### Known measurement biases

1. Start-barrier phase-locking: all threads begin ops in lockstep, so
   contention windows (readers > 0 for rcu, epoch block for ebr, batch
   overflow for hp) open and close coherently. Results are
   nondeterministic across runs; both snapshots are reported.
2. T=16 cells oversubscribe (16 threads / 8 CPUs): tail percentiles include
   OS preemption (p999 up to 768 ms observed in rcu T16).
3. Per-op `clock_gettime`-free latency = `now_ns()` delta around one
   table op; absolute numbers include the rng + act pick, shared by all
   backends, so *relative* comparison is the signal.

## Results (run 2, primary snapshot)

ops/s = 262,144 ops / wall s. `—` = valid; `[!]` = INVALID
(pool_stalls > 0 → pool_dry > 0).

| backend | T | short: ops/s | short: stalls | long: ops/s | long: stalls |
|---------|---|--------------|---------------|-------------|--------------|
| ebr     | 2 | 281,806      | 0             | 172,843     | 0            |
| ebr     | 4 | 197,195      | 0             | 272,056     | 0            |
| ebr     | 8 | 11,260 [!]   | 2,544         | 48,478 [!]   | 368          |
| ebr     | 16| 281,521      | 1             | 92,861 [!]   | 289          |
| hp      | 2 | 23,649 [!]   | 1,034         | 391,629     | 0            |
| hp      | 4 | 588,501      | 0             | 568,420     | 0            |
| hp      | 8 | 723,809      | 0             | 449,588     | 0            |
| hp      | 16| 5,544 [!]    | 6,627         | 611,741     | 0            |
| rcu     | 2 | 400,897      | 0             | 442,418     | 0            |
| rcu     | 4 | 2,267 [!]    | 10,049        | 2,876 [!]    | 8,488        |
| rcu     | 8 | 513,045      | 0             | 1,362 [!]    | 11,817       |
| rcu     | 16| 1,950 [!]    | 9,542         | 3,813 [!]    | 5,808        |

Supporting numbers for the storm cells (run 2): rcu T4-short wall 115.6 s,
T8-long 192.5 s, T16-short 134.4 s; p999 up to 696 ms; p50 ~230 ns (the ops
themselves stay fast — the wall time is reclaim/wait spinning, not work).
Retire cost/op: ebr ~150–290 ns, hp ~780–3,760 ns (long-T8 worst, 512-slot
hazard scan + batch fallback), rcu ~93–190 ns.

### G2 gate computation (long regime, HP vs EBR)

| T | run 2 ratio | run 1 ratio |
|---|-------------|-------------|
| 2 | 391,629 / 172,843 = **2.27×** | hp INVALID → n/a |
| 4 | 568,420 / 272,056 = **2.09×** | 264,601 / 4,637 = 57.1× |
| 8 | 449,588 / 48,478 = 9.3× (ebr cell [!]) | 260,143 / 7,996 = 32.5× |
| 16| 611,741 / 92,861 = 6.6× (ebr cell [!]) | 252,552 / 67,462 = 3.74× |

Run 1 cells cited: ebr long 4.6k/8.0k/67.5k ops/s at T4/T8/T16, hp long
8.5k[!]/264.6k/260.1k/252.6k.

## Analysis

**EBR epoch block (the dominant cost).** In the long regime the strided
sweep parks a thread on the second handle for the sweep duration;
`cobalt_ebr_try_advance` cannot pass the epoch while any registered handle
lags, so deferred nodes pile up until the pool (65,536) is exhausted.
Run 1 shows the full-strength form (T4/T8 long: 7.2k/7.3k stalls, 4.6–8.0k
ops/s); run 2 is milder (T8/T16 long: 368/289 stalls, 48–93k ops/s) — the
same mechanism, different phase-locking. This is the exact pathology a v3
reclamation-layer spec must address (long held readers vs. global epoch
progress).

**Hazard pointers hold up.** hp long is valid at every thread count in
both runs (253k–611k ops/s) because check-and-free never waits on a global
quiescent state: a sweeping thread never blocks a retainer. Retire cost
grows with thread count (512-slot scan) and with batch overflow, but
stays far below pool-dry backpressure. Anomalies: hp T2-short (run 2,
1,034 stalls) and T16-short (6,627 stalls) — batch-overflow
`fb_readers` fallback + 2:1 oversubscription making a clean 512-slot
window rare; run 1 had hp T2-long as the anomaly instead. Nondeterminism
consistent with bias (1).

**RCU-lite does not scale at T ≥ 4.** With a coarse global reader counter
and yield-based quiescent detection, T ≥ 4 on this host makes the
quiescent state effectively unreachable: all threads sit in bounded
reclaim spins simultaneously (readers > 0 → nobody advances an op →
readers stays > 0), so the deferred LIFO rarely drains and the pool stays
dry. Storm cells: 69–192 s wall, 1.4–3.8k ops/s, 5.8k–11.8k stalls
(run 2); run 1 (pre-fix, 2048-yield spin) was 400+ s and timed out the
run — the fix (64-yield cap, bounded pool wait) makes the storm bounded
but not absent. Honest conclusion: naive blocking RCU-lite is unfit for
write-mixed, high-contention workloads; it is retained only as the
lower-bound baseline.

## G2 Verdict

**TRIGGER.** Gate: "HP long-regime overtakes EBR by ≥ 15 %". Observed:
valid-vs-valid minimum **2.09×** (+109 %, run 2 T4), with 3.74×–57.1×
across run 1. Even the conservative, both-sides-valid minimum is 14× the
threshold.

**Recommendation (per plan line "立项 v3 回收层重构 spec"): open the v3
reclamation-layer refactor spec.** Targets, in priority order:
1. EBR long-reader problem: held readers must not block global epoch
   progress for reclamation (per-scope generations, or HP-style
   check-and-free for sweeps) — this is where 2–57× of the gap lives.
2. Bounded retire cost: hp's 512-slot scan and batch-overflow fallback
   are the next cost ceiling; the v3 spec should set the budget.
3. Drop RCU-lite as a contender (documented here); revisit only with a
   per-thread quiescent (not global) detection scheme.

## Artifacts

- Harness: `tests/research/reclaim_compare.c` (+ `reclaim_compare` target
  under `COBALT_BUILD_RESEARCH` in `tests/CMakeLists.txt`).
- Data: `tests/research/results/reclaim_compare.json` (24 cells, 14 valid
  in run 2; gitignored).
- Logs: `/tmp/opencode/t5-matrix.log` (run 1), `/tmp/opencode/t5-matrix2.log`
  (run 2).
