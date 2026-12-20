# SPEC: Core Object System (Layer 6)

**Module:** `include/cobalt/core/`, `src/core/`  
**Files:** object.h, object.c, class.h, class.c, interface.h, interface.c

## 1. Overview

The Core Object System provides the foundation for Cobalt's object-oriented capabilities in C11.
It implements single inheritance with multi-interface support, runtime-registered methods and
properties, RTTI, and atomic reference counting.

## 2. Data Structures

### 2.1 CobaltObject (Base Structure)

All public objects begin with this header:

```c
typedef struct cobalt_object {
    _Atomic uint64_t ref_count;      // Atomic reference count
    cobalt_class_t *class;           // Pointer to class metadata (RTTI)
} cobalt_object_t;
```

`_Static_assert`s in `object.h` keep `ref_count` at offset 0 and `class` immediately after it,
so any derived object pointer can be safely cast to `cobalt_object_t *`.

### 2.2 CobaltClass (Type Metadata)

```c
typedef struct cobalt_method {
    const char *name;
    void *(*invoke)(cobalt_object_t *self, void **args, size_t arg_count);
} cobalt_method_t;

typedef struct cobalt_property {
    const char *name;
    void *(*get)(cobalt_object_t *self);
    void (*set)(cobalt_object_t *self, void *value);
} cobalt_property_t;

typedef struct cobalt_class {
    const char          *name;
    size_t               method_count;
    cobalt_method_t    **methods;
    size_t               property_count;
    cobalt_property_t  **properties;
    struct cobalt_class *base_class;     // Single inheritance parent
    int                  abstract;       // Abstract class flag
    cobalt_allocator_t  *alloc;          // Allocator inherited by objects
} cobalt_class_t;
```

Methods and properties are registered at runtime (not build-time `.rodata` vtables); the class
owns its name and tables and frees them in `cobalt_class_destroy`.

## 3. API Reference

### 3.1 Object Lifecycle

| Function | Description |
|----------|-------------|
| `cobalt_object_new(cls, extra_size)` | Allocate object with ref_count = 1; allocation uses the class's allocator (or the system allocator) |
| `cobalt_object_ref(obj)` | Increment reference count (thread-safe) |
| `cobalt_object_unref(obj)` | Decrement; free the object memory when the count reaches zero (no destructor callback) |
| `cobalt_object_get_class(obj)` | Return class metadata for RTTI |
| `cobalt_object_get_ref_count(obj)` | Return the current reference count |

### 3.2 Class Management

| Function | Description |
|----------|-------------|
| `cobalt_class_create(name, base)` | Create a class (with optional base class) |
| `cobalt_class_create_with_allocator(name, base, alloc)` | Create a class whose metadata and objects use `alloc` |
| `cobalt_class_add_method(cls, name, invoke)` | Register a method on the class |
| `cobalt_class_add_property(cls, name, get, set)` | Register a property with getter/setter |
| `cobalt_class_is_abstract(cls)` | Query the abstract flag |
| `cobalt_class_destroy(cls)` | Free class resources |

### 3.3 Interface Support

```c
int cobalt_object_implements(cobalt_object_t *obj, cobalt_interface_t *iface);
```

Interfaces are created/destroyed with `cobalt_interface_new` / `cobalt_interface_destroy` (and
`*_with_allocator` variants). There is no `cobalt_object_query_interface` or
`cobalt_object_inject_interface` function; use `cobalt_object_implements` for interface checks.

## 4. Usage Example

```c
cobalt_class_t *base_cls = cobalt_class_create("Base", NULL);
cobalt_class_t *derived_cls = cobalt_class_create("Derived", base_cls);

cobalt_object_t *obj = cobalt_object_new(derived_cls, sizeof(MyData));

cobalt_object_ref(obj);
// ... use obj ...
cobalt_object_unref(obj);
```

## 5. Thread Safety

- Reference count operations use C11 atomics (lock-free on supported platforms).
- Vtable/method tables are read-only after initialization, so reads are safe concurrently.
- Class creation is not thread-safe; serialize during initialization.

## 6. Memory Allocation

Objects are allocated using the allocator attached to their class (`cobalt_class_create_with_allocator`),
falling back to the system allocator. There is no separate `cobalt_object_new_with_allocator`
function — allocator selection happens at class creation time.
