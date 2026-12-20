# SPEC: Container Interfaces (Layer 5)

**Module:** `include/cobalt/interface/`  
**Files:** sequence.h, map.h, iterator.h

## 1. Overview

Container interfaces define virtual contracts that concrete collections implement. They enable
algorithm-layer independence: algorithms operate on interfaces, not concrete types.

## 2. Sequence Interface

Represents ordered collections. The vtable is embedded as the first member of concrete types;
`offsetof(cobalt_sequence_t, size) == 0` is enforced by a static assert.

```c
typedef struct cobalt_sequence cobalt_sequence_t;
typedef struct cobalt_iterator cobalt_iterator_t;

struct cobalt_sequence {
    size_t (*size)(cobalt_sequence_t *self);
    int (*is_empty)(cobalt_sequence_t *self);
    void (*add)(cobalt_sequence_t *self, void *item);   // void for stable ABI
    void (*remove)(cobalt_sequence_t *self, void *item);
    cobalt_iterator_t *(*iterator)(cobalt_sequence_t *self);
    void *(*get_at_index)(cobalt_sequence_t *self, size_t index);
};
```

Public wrappers (`cobalt_sequence_add`, `cobalt_sequence_remove`, etc.) provide the real
error-reporting contract; the `add` slot stays `void` so the ABI is stable, and a failed add
must leave the size unchanged (the error is visible via `cobalt_error_set`).

The interface intentionally has no indexed-access slot for generic algorithms beyond
`get_at_index`; container-specific APIs (e.g. `cobalt_list_get`) remain the primary accessor.

## 3. Map Interface

Represents key-value mappings with explicit key lengths:

```c
typedef struct cobalt_map cobalt_map_t;
typedef struct cobalt_map_iterator cobalt_map_iterator_t;

typedef struct cobalt_map_pair {
    const void *key;
    void       *value;
} cobalt_map_pair_t;

struct cobalt_map {
    void  *(*get)(cobalt_map_t *self, const void *key, size_t key_len);
    int    (*put)(cobalt_map_t *self, const void *key, size_t key_len, void *value);
    int    (*remove)(cobalt_map_t *self, const void *key, size_t key_len);
    int    (*contains)(cobalt_map_t *self, const void *key, size_t key_len);
    void   (*clear)(cobalt_map_t *self);
    size_t (*size)(cobalt_map_t *self);
    int    (*is_empty)(cobalt_map_t *self);
    cobalt_map_iterator_t *(*iterator)(cobalt_map_t *self);
    void   (*destroy)(cobalt_map_t *self);
};
```

HashMap, TreeMap, and Set implement this interface. Map iteration uses
`cobalt_map_iterator_create` / `cobalt_map_iterator_has_next` / `cobalt_map_iterator_next` /
`cobalt_map_iterator_destroy`.

## 4. Iterator Interface

Provides traversal over sequences:

```c
typedef struct cobalt_iterator cobalt_iterator_t;

cobalt_iterator_t *cobalt_iterator_new(cobalt_sequence_t *seq);
cobalt_iterator_t *cobalt_iterator_new_with_allocator(cobalt_sequence_t *seq,
                                                       cobalt_allocator_t *alloc);
int    cobalt_iterator_has_next(cobalt_iterator_t *iter);
void  *cobalt_iterator_next(cobalt_iterator_t *iter);
void   cobalt_iterator_destroy(cobalt_iterator_t *iter);
void   cobalt_iterator_destroy_with_allocator(cobalt_iterator_t *iter, cobalt_allocator_t *alloc);
```

## 5. Design Notes

- All interfaces use explicit vtable pointers, making ABI stable across compilation units.
- Interfaces are embeddable as first members of concrete structures.
- Allocator-aware `*_with_allocator` creation/destruction variants are available for iterators.
