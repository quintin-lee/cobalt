# SPEC: Memory Subsystem (Layer 7a)

**Module:** `include/cobalt/memory/`, `src/memory/`  
**Files:** allocator.h, arena.h, pool.h, slab.h, ebr.h, checking_allocator.h, and corresponding `.c` files

## 1. Overview

The Memory subsystem provides flexible allocation strategies that can be injected into any component, enabling memory autonomy across the entire framework. All allocations go through an allocator vtable, allowing runtime swap of allocation strategies without changing client code.

## 2. Allocator Interface

```c
typedef struct cobalt_allocator {
    void *(*alloc)(struct cobalt_allocator *self, size_t size);
    void (*free)(struct cobalt_allocator *self, void *ptr);
    void *(*realloc)(struct cobalt_allocator *self, void *ptr, size_t new_size);
} cobalt_allocator_t;
```

The `self` pointer enables a vtable-style interface where any allocator implementation provides its own function pointers.

## 3. Allocator Implementations

### 3.1 SystemAllocator

Wraps standard `malloc`/`free`/`realloc`:

```c
static const cobalt_allocator_t system_allocator = {
    .alloc   = sys_alloc,   /* wraps malloc */
    .free    = sys_free,    /* wraps free */
    .realloc = sys_realloc  /* wraps realloc */
};
```

Default allocator used when no custom strategy is specified.

### 3.2 ArenaAllocator (Region-based)

Pre-allocates a contiguous memory block. Allocation proceeds by bumping a pointer; destruction resets the entire arena (O(1) cleanup). Ideal for transient workloads or per-frame allocation patterns.

**Key functions:**
- `cobalt_arena_create(size)` — allocate arena buffer
- `cobalt_arena_alloc(arena, size)` — bump-pointer allocation
- `cobalt_arena_reset(arena)` — deallocate all at once
- `cobalt_arena_destroy(arena)` — free buffer

### 3.3 PoolAllocator (Implemented)

`cobalt_pool_t` is a fixed-size block pool (`cobalt_pool_create`, `cobalt_pool_alloc`,
`cobalt_pool_free`, `cobalt_pool_destroy`) that prevents fragmentation for frequent small
allocations. `cobalt_pool_create_with_allocator` injects a backing allocator.

### 3.4 SlabAllocator (Implemented)

`cobalt_slab_t` is a size-class slab allocator (`cobalt_slab_create`, `cobalt_slab_alloc`,
`cobalt_slab_free`, `cobalt_slab_destroy`) with `cobalt_slab_create_with_allocator` for
allocator injection.

### 3.4b Hardened Checking Allocator

`cobalt_checking_allocator_t` wraps the system allocator with canaries, a live-block registry
(double-free / foreign-pointer detection), header magic, poison-on-free, and leak reports at
destroy. A violation handler supports non-aborting observation. See `checking_allocator.h`.

### 3.5 3-Epoch Safe Memory Reclamation Engine (`cobalt_ebr_t`)

Pure C11 wait-free memory reclamation based on Keir Fraser / Herlihy-Lev-Shavit 3-Epoch state machine ($e \in \{0, 1, 2\}$). Solves the concurrent read-side ABA and use-after-free problems without garbage collection or global stop-the-world pauses.

**Header:** `include/cobalt/memory/ebr.h`  
**Source:** `src/memory/ebr.c`

**Key Features:**
- **Cache-Line Aligned Handles**: Per-thread handles (`cobalt_ebr_handle_t`) with `_Alignas(64)` preventing false sharing.
- **Wait-Free Enter/Exit**: $O(1)$ critical section entry and exit using relaxed writes and release/acquire fences.
- **Two-Epoch Retirement Invariant**: Items retired in epoch $e$ are guaranteed safe to reclaim when the global epoch reaches $(e + 2) \bmod 3$.
- **Automatic Thread Cleanup**: Thread-local handles registered with POSIX `pthread_key_create` destructors, guaranteeing automatic retirement flush upon thread termination.
- **Quiescence Barrier**: `cobalt_ebr_sync` synchronously drives 3 epoch transitions for deterministic cleanup and teardown.

```c
cobalt_ebr_t *ebr = cobalt_ebr_create(NULL);
cobalt_ebr_handle_t *h = cobalt_ebr_register(ebr);
cobalt_ebr_enter(h);
// ... read lock-free data structures safely ...
cobalt_ebr_exit(h);
// Retire an unlinked node (free_fn(ptr, user_data)):
cobalt_ebr_retire(h, node, my_free_fn, user_data);
cobalt_ebr_unregister(h);
cobalt_ebr_destroy(ebr);
```

## 4. Allocator Injection Pattern

Objects inherit the allocator attached to their class at class-creation time
(`cobalt_class_create_with_allocator`), keeping the object header fixed-size:

```c
cobalt_class_t *cls = cobalt_class_create_with_allocator("MyClass", NULL, &arena_allocator);
cobalt_object_t *obj = cobalt_object_new(cls, sizeof(MyData));
```

There is no `cobalt_object_new_with_allocator`; allocator selection happens at class creation.
The same injection pattern applies to containers (e.g. `cobalt_vector_create_with_allocator`).

## 5. Error Handling on Allocation

All allocator functions return `NULL` on failure. Higher-level constructors should check and propagate errors via the Runtime Error subsystem (Layer 7b).
