# POC-A3 / P2-B — Windows IPC closed-loop skeleton (CreateProcess)

**Date:** 2026-12-12 · **Roadmap task:** 7 of 8 · **Status:** skeleton committed; Windows side **not compile-verified locally** (see Verification & gap)

## Purpose

Close the cross-platform test gap for the shared-memory IPC layer (`cobalt_shm` +
`cobalt_shm_channel`): the four POSIX `fork()` stress/crash scenarios in
`tests/unit/test_shm.c` had no Windows equivalent because Windows has no `fork`.
This task adds a `#ifdef _WIN32` **CreateProcess closed-loop** set of tests that
exercises the same protocol guarantees, plus a crash-recovery test that
documents — without changing — the crash semantics of named-mapping SHM.

The POSIX branch is **unchanged in behavior**: only the shared helpers
(CRC32 table + `calc_crc32`, message/item layouts, event-loop drain handler)
were hoisted out of the `#ifndef _WIN32` block into a shared section so both
platforms reuse one definition.

## What was added

### 1. Re-exec child model (`tests/test_runner.c`)

`main()` gains, under `#ifdef _WIN32`:

```c
if (argc > 1 && strcmp(argv[1], "--shm-child") == 0) {
    return cobalt_test_shm_child_main(argc - 2, argv + 2);
}
```

A parent test re-spawns **the same binary** with `--shm-child <role> <args…>`;
the child runs only its role and exits, never the full suite.

### 2. Child roles + tests (`tests/unit/test_shm.c`, new `#ifdef _WIN32` block)

| POSIX scenario (unchanged) | Windows equivalent (new) | Protocol guarantee |
|---|---|---|
| `fork` SPSC 50k CRC stream | `test_shm_win_spsc_stream` — `win_spawn_child` → role `spsc` | 50k variable-length msgs, per-msg CRC32 + index intact across processes |
| `fork` MPMC 2P+2C 50k | `test_shm_win_mpmc_contention` — roles `mpmc_prod`×2 + `mpmc_cons`×2, cross-process counter SHM | No loss/dup under 2P+2C; 50k items all received exactly once |
| `fork` EventLoop drain 10k | `test_shm_win_eventloop_drain` — role `ev` | Event-loop drains 10k cross-process msgs without corruption |
| `fork` + `SIGKILL` crash | `test_shm_win_crash_recovery` — role `crash` + `TerminateProcess` | Uncommitted reserve never published (`EMPTY_CONTAINER`); channel usable post-crash; fresh client connects |

Shared helpers hoisted to the shared section (used by **both** platforms):
`g_crc32_table` / `init_crc32_table` / `calc_crc32`, `fork_spsc_msg_hdr_t`,
`fork_mpmc_item_t`, `fork_mpmc_tracker_t`, `fork_ev_ctx_t`, `on_fork_ev_msg`.

Spawn plumbing: `win_spawn_child` (`CreateProcessA` with stdout→NUL, 60 s
`WaitForSingleObject`), `win_reap_child` (exit-code harvest).

## Platform semantic divergences (documented, code under test unchanged)

1. **Named mappings, no unlink primitive.** On `_WIN32`, `cobalt_shm_unlink`
   (`src/platform/shm.c:366`) formats the name and **returns `COBALT_SUCCESS`
   as a no-op** — Win32 has no `shm_unlink`. A named file mapping is released
   when its *last* handle is closed. The Windows tests therefore rely on
   `cobalt_shm_channel_destroy` / handle-close for cleanup; the leading
   `cobalt_shm_unlink(name)` call is retained for parity and is harmless, but
   it is **not** a cleanup mechanism on Windows.
2. **Notifier = named Win32 event.** `cobalt_notifier_create` on `_WIN32`
   (`src/platform/notifier.c`) uses `CreateEventA`/`OpenEventA` with a
   plain name (leading `/` stripped). These are **session-scoped** (no
   `Global\` prefix), so parent/child in the same session share them
   correctly; a cross-session (service) use would need a `Global\` name.
3. **`fork` → `CreateProcess` re-exec.** No copy-on-write: each process
   maps the shared region independently; only the shared page (the channel
   / counter buffer) is cross-process visible.
4. **`kill(SIGKILL)` → `TerminateProcess(h, code)`.** No `SIGKILL` on
   Windows; `TerminateProcess` is the closest abrupt-kill analogue.

## POC-A3 crash-semantics finding

The Windows crash test proves the **protocol** invariant that the POSIX
crash test already proved: a `reserve` that was not `commit`-ted is never
published, so after the peer dies the container reads `EMPTY_CONTAINER`,
the server keeps working, and a fresh client can connect.

**Durability caveat (recorded, not asserted):** `FlushViewOfFile` /
`FlushFileBuffers` on a pagefile-backed named mapping do **not** equal
`fsync` to non-volatile storage — the shared region lives in the system
pagefile and is not guaranteed persistent across a power loss. The IPC
channel is designed for liveness, not durability; the crash-recovery test
asserts protocol integrity only, and deliberately makes **no** persistence
claim. That is the intended POC-A3 conclusion.

## Verification & gap

- **Linux (verified):** `cmake --build build-ctest --target cobalt_test`
  clean under `-Werror`; full `ctest` **64/64 passed** in 30 s — including
  all four POSIX fork scenarios, confirming the helper hoist broke nothing.
- **Windows (NOT verified locally):** no `x86_64-w64-mingw32-gcc` and no
  `wine` are available on this host, so the `#ifdef _WIN32` block was **not
  compile-checked** and cannot be syntax-checked here. The `windows` CI job
  (MinGW-w64) is the first real compile check. Flagged risks that may need a
  first-Windows-CI fix-up pass:
  - Win32 channel backend must support `create_if_missing` + `open` by name
    in two separate processes (assumed, unverified).
  - Event-loop integration assumes the channel's notifier (named event)
    integrates with `cobalt_eventloop` on Windows.
  - `TerminateProcess` + handle lifetime in `win_reap_child`.

  Until a Windows CI pass, treat the Windows side as a **skeleton**: the
  logic mirrors the proven POSIX tests, but it has never executed.

## Files

- `tests/test_runner.c` — `--shm-child` dispatch + extern.
- `tests/unit/test_shm.c` — hoisted shared helpers; new `#ifdef _WIN32`
  child roles, spawn/reap helpers, and 4 tests; registration in `test_shm()`.
