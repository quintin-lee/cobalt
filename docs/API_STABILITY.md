# API Stability Policy

## Versioning

Cobalt follows [Semantic Versioning](https://semver.org/) (MAJOR.MINOR.PATCH).

| Version Bump | Meaning |
|---|---|
| MAJOR (3.0.0) | Breaking API changes; ABI may change |
| MINOR (2.1.0) | New features added in a backward-compatible manner |
| PATCH (2.0.1) | Bug fixes; no API changes |

## Stability Guarantees

### Stable API (L3–L8, containers, algorithms, runtime)

- Function signatures for public headers under `include/cobalt/` are stable within a MAJOR version.
- New functions may be added; existing functions will not have their signatures changed.
- Error codes in `cobalt_error_t` may gain new values but existing values are unchanged.

### Extension APIs (marked `_ext`)

- Functions suffixed with `_ext` (e.g., `cobalt_hashmap_create_ext`) are extension APIs.
- They may change or be removed in a MINOR release without a MAJOR bump.
- Use them at your own risk in production-critical code.

### Opaque Types

- All container types (`cobalt_vector_t`, `cobalt_hashmap_t`, `cobalt_buffer_t`, `cobalt_lfqueue_t`, etc.) are opaque handles.
- Internal fields must not be accessed directly.
- Use the provided getter/setter/iterator APIs.

### Module-level APIs (L2: JSON, EventLoop, ThreadPool)

- JSON parsing/serialization API is stable but the internal `json_node_t` representation is opaque.
- Event loop API (`cobalt_eventloop_*`, `cobalt_stream_*`) and ThreadPool API (`cobalt_threadpool_*`, `cobalt_waitgroup_*`) are stable within a MAJOR version.

## Container Ownership & Error Contract

- Containers store **non-owning** `void *` element pointers. Destroying a container
  (`cobalt_vector_destroy`, `cobalt_hashmap_destroy`, ...) frees only the container's own
  internal storage; it never frees the objects referenced by its elements. Callers own element
  lifetime and must keep elements alive for as long as the container references them.
- Reference-counted `cobalt_object_t` instances are freed when their last reference is released
  (`cobalt_object_unref`).
- Some interface slots return `void` for ABI stability (e.g. `cobalt_sequence_t::add`). They cannot
  carry an error code directly: failures are recorded in the thread-local error state
  (`cobalt_error_get()`), and `cobalt_sequence_add()` additionally detects failure by comparing
  size before and after the call. On trusted paths, prefer the error-returning concrete APIs
  (`cobalt_vector_push()`, `cobalt_hashmap_put()`, ...).

## What is NOT Covered

- Example programs and benchmarks are not part of the public API.
- Header-only utility macros (e.g., `cobalt_foreach`) may change between MINOR versions.
- Build system files (`CMakeLists.txt`, `*.pc.in`) are for library consumers and may evolve.

## Migration Guide

When upgrading between MAJOR versions, consult `CHANGELOG.md` for breaking change notes.
