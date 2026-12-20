# API Reference — Memory Subsystem (Layer 7a)

**Module:** `include/cobalt/memory/`  
**Dependencies:** `platform/thread.h` (mutex), `stdatomic.h`

## Overview

The memory subsystem provides pluggable allocation strategies. All framework components use the
default system allocator unless a custom allocator is injected. The layer also provides
Epoch-Based Reclamation (EBR) for lock-free data structures and a hardened checking allocator
for debugging.

## Allocator Interface

```c
typedef struct cobalt_allocator {
    void *(*alloc)(struct cobalt_allocator *self, size_t size);
    void (*free)(struct cobalt_allocator *self, void *ptr);
    void *(*realloc)(struct cobalt_allocator *self, void *ptr, size_t new_size);
} cobalt_allocator_t;
```

The `self` pointer enables vtable-style dispatch, allowing any allocation strategy to be
swapped at runtime.

### Functions

| Function | Description |
|----------|-------------|
| `cobalt_allocator_get_system()` | Get the default system allocator (wraps `malloc`/`free`/`realloc`) |
| `cobalt_allocator_alloc(self, size)` | Allocate `size` bytes |
| `cobalt_allocator_free(self, ptr)` | Free an allocated block |
| `cobalt_allocator_realloc(self, ptr, new_size)` | Resize an allocation |

`alloc` and `realloc` return `NULL` on failure; callers must check return values.

## Arena Allocator (`arena.h`)

```c
#include "cobalt/memory/arena.h"

cobalt_arena_t *cobalt_arena_create(size_t initial_size);
void            cobalt_arena_destroy(cobalt_arena_t *arena);
void           *cobalt_arena_alloc(cobalt_arena_t *arena, size_t size);
void            cobalt_arena_reset(cobalt_arena_t *arena);
```

- `create`: allocates a contiguous buffer (grows on demand).
- `alloc`: bump-pointer allocation; returns an aligned pointer.
- `reset`: sets the used offset to 0 — O(1) "free" of all allocations.
- `destroy`: frees the underlying buffer.

### Use Cases

- Per-frame or per-request transient allocations
- Batch object creation where all objects share a lifetime
- Reducing fragmentation in long-running applications

### Lifetime Warning

After `cobalt_arena_reset()` or `cobalt_arena_destroy()`, **all pointers obtained from that arena
become invalid**. Do not access freed arena memory.

## Pool and Slab Allocators (`pool.h`, `slab.h`)

Contrary to older documentation, both are implemented:

- `cobalt_pool_t` — fixed-size block pool (`cobalt_pool_create`, `cobalt_pool_alloc`,
  `cobalt_pool_free`, `cobalt_pool_destroy`).
- `cobalt_slab_t` — size-class slab allocator (`cobalt_slab_create`, `cobalt_slab_alloc`,
  `cobalt_slab_free`, `cobalt_slab_destroy`).

Both accept an injected `cobalt_allocator_t` via their `*_with_allocator` creation functions.

## Epoch-Based Reclamation (`ebr.h`)

`cobalt_ebr_t` is a three-epoch safe memory reclamation engine for lock-free data structures.
Threads register a handle (`cobalt_ebr_register`), enter/exit critical sections
(`cobalt_ebr_enter` / `cobalt_ebr_exit`), and retire nodes with a free callback
(`cobalt_ebr_retire`). Reclamation is driven by global epoch advancement
(`cobalt_ebr_try_advance`, `cobalt_ebr_sync`). It is used internally by the lock-free skiplist
and hashmap.

## Hardened Checking Allocator (`checking_allocator.h`)

`cobalt_checking_allocator_t` wraps the system allocator with debug-only safety checks:

- front/back canaries detect out-of-bounds writes,
- a live-block registry detects double frees and foreign pointers,
- header magic detects corrupted metadata,
- freed bytes are poisoned (`0xDD`) to surface stale-pointer use,
- destroy reports blocks that were never freed.

It is a drop-in `cobalt_allocator_t` (`cobalt_checking_allocator_base()` returns the vtable).
A violation handler (`cobalt_checking_allocator_set_violation_handler`) lets tests observe
corruption without aborting; otherwise corruption aborts and leaks are reported. See
`tests/unit/test_checking_allocator.c` for examples.
