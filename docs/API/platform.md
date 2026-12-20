# API Reference — Platform (Layer 8)

**Module:** `include/cobalt/platform/`

## Overview

The platform layer abstracts OS and hardware differences: platform detection, atomic
operations, thread primitives, shared memory, notifiers, and debug assertions. It is the
foundation layer upon which all other layers depend.

## Platform Detection (`platform.h`)

```c
#include "cobalt/platform/platform.h"

typedef enum {
    COBALT_PLATFORM_UNKNOWN = 0,
    COBALT_PLATFORM_WINDOWS = 1,
    COBALT_PLATFORM_MACOS   = 2,
    COBALT_PLATFORM_LINUX   = 3,
    COBALT_PLATFORM_OTHER   = 99,
} cobalt_platform_id_t;
```

| Function | Description |
|----------|-------------|
| `cobalt_platform_get_id()` | Returns the platform enum (compile-time detection) |
| `cobalt_platform_get_handle()` | Returns an opaque platform handle (`NULL` if unavailable) |

### Compile-Time Macros

`COBALT_IS_WINDOWS`, `COBALT_IS_MACOS`, `COBALT_IS_LINUX` are defined in `platform.h` for
platform branching.

## Atomic Operations (`atomic.h`)

```c
#include "cobalt/platform/atomic.h"

typedef struct cobalt_atomic {
    _Atomic int value;
} cobalt_atomic_t;
```

| Function | Description |
|----------|-------------|
| `cobalt_atomic_create(initial)` | Create and initialize an atomic variable |
| `cobalt_atomic_get(a)` | Read value (`memory_order_acquire`) |
| `cobalt_atomic_set(a, val)` | Write value (`memory_order_release`) |
| `cobalt_atomic_increment(a)` | Atomic increment (`memory_order_relaxed`) |
| `cobalt_atomic_decrement(a)` | Atomic decrement (`memory_order_relaxed`) |

All operations use C11 `<stdatomic.h>`.

## Thread Primitives (`thread.h`)

Implemented (the older "planned" note was removed): threads (`cobalt_thread_create`,
`cobalt_thread_join`), mutexes (`cobalt_mutex_create`, `cobalt_mutex_lock`,
`cobalt_mutex_unlock`, `cobalt_mutex_destroy`), condition variables, and atomic flags.
Note that `cobalt_mutex_destroy` also frees the mutex object.

## Shared Memory & Notifiers (`shm.h`, `notifier.h`)

- `cobalt_shm_t` — cross-platform shared memory mapping (`shm_open`/`mmap` on POSIX,
  `CreateFileMapping` on Windows).
- `cobalt_notifier_t` — cross-platform event signaling (Linux `eventfd`, named FIFO on POSIX,
  named events on Windows), with a pollable descriptor via `cobalt_notifier_get_fd()`.

## Debug Assertions (`debug_assert.h`)

- `COBALT_ASSERT(expr)` — internal invariant; reports and aborts in Debug builds (active only
  when `COBALT_DEBUG` is defined, which CMake sets for Debug configurations).
- `COBALT_CHECK(event, expr, msg)` — non-aborting bounds/argument diagnostic; compiles to
  nothing in Release.
- `cobalt_debug_set_handler(handler, user_data)` — install a custom diagnostic handler;
  `NULL` restores the default stderr logger.
