# API Reference — Core Object System (Layer 6)

**Module:** `include/cobalt/core/`  
**Dependencies:** `platform.h`, `stdatomic.h`, `memory/allocator.h`

## Overview

The core object system provides single-inheritance class support, atomic reference counting,
and RTTI (runtime type information). Objects embed a `cobalt_object_t` header as their first
member.

```c
typedef struct cobalt_object {
    _Atomic uint64_t ref_count;
    cobalt_class_t *class;
} cobalt_object_t;
```

## Object Lifecycle

```c
#include "cobalt/core/object.h"

cobalt_class_t *cls = cobalt_class_create("MyClass", NULL);
cobalt_object_t *obj = cobalt_object_new(cls, sizeof(MyData));

cobalt_object_ref(obj);   // ref_count: 1 -> 2
cobalt_object_unref(obj); // ref_count: 2 -> 1
cobalt_object_unref(obj); // ref_count: 1 -> 0, memory freed
```

### Object Functions

| Function | Description |
|----------|-------------|
| `cobalt_object_new(cls, extra_size)` | Allocate object with ref_count = 1; `NULL` on OOM |
| `cobalt_object_ref(obj)` | Increment reference count (thread-safe) |
| `cobalt_object_unref(obj)` | Decrement; frees the object memory when count reaches 0 |
| `cobalt_object_get_class(obj)` | Get class metadata for RTTI |
| `cobalt_object_get_ref_count(obj)` | Get the current reference count |

> **Note:** `cobalt_object_unref` frees the object memory only; it does **not** invoke a
> destructor callback. Subclasses owning resources must release them explicitly before the
> final unref.

### Null Safety

All object functions handle `NULL` gracefully — `cobalt_object_ref(NULL)` and
`cobalt_object_unref(NULL)` are no-ops.

## Class System (`class.h`)

```c
typedef struct cobalt_class cobalt_class_t;

cobalt_class_t *cobalt_class_create(const char *name, cobalt_class_t *base_class);
cobalt_class_t *cobalt_class_create_with_allocator(const char *name,
                                                   cobalt_class_t *base_class,
                                                   cobalt_allocator_t *alloc);
int             cobalt_class_add_method(cobalt_class_t *cls,
                                        const char *name,
                                        void *(*invoke)(cobalt_object_t *, void **, size_t));
int             cobalt_class_add_property(cobalt_class_t *cls,
                                          const char *name,
                                          void *(*get)(cobalt_object_t *),
                                          void (*set)(cobalt_object_t *, void *));
int             cobalt_class_is_abstract(cobalt_class_t *cls);
void            cobalt_class_destroy(cobalt_class_t *cls);
```

- Single inheritance via `base_class`.
- Methods and properties are registered at runtime.
- Class creation is not thread-safe; serialize during initialization.
- `cobalt_class_create_with_allocator` allocates the class and all its metadata from the
  supplied allocator; objects created from that class inherit the allocator. The class must
  outlive its objects.

## Interface System (`interface.h`)

```c
typedef struct cobalt_interface cobalt_interface_t;

cobalt_interface_t *cobalt_interface_new(cobalt_interface_vtable_t *vtable);
cobalt_interface_t *cobalt_interface_new_with_allocator(cobalt_interface_vtable_t *vtable,
                                                        cobalt_allocator_t *alloc);
void                cobalt_interface_destroy(cobalt_interface_t *iface);
void                cobalt_interface_destroy_with_allocator(cobalt_interface_t *iface,
                                                            cobalt_allocator_t *alloc);
int                 cobalt_object_implements(cobalt_object_t *obj, cobalt_interface_t *iface);
```

`cobalt_interface_t` supports multi-interface implementation. Method dispatch uses
`cobalt_object_implements()` checks.

## Thread Safety

- `cobalt_object_ref`/`unref` use C11 atomics (lock-free on supported platforms).
- Vtable reads are safe for concurrent access (read-only after init).
- Class/interface creation must be serialized.
