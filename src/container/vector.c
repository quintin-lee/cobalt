/**
 * @file vector.c
 * @brief Implementation file of the dynamic array (Vector) container
 *
 * Implements the dynamic array interfaces defined in vector.h, including basic operation functions
 * as well as the implementation of its base class interface cobalt_sequence_t.
 */

#include "cobalt/container/vector.h"
#include "cobalt/interface/iterator.h"
#include "cobalt/memory/allocator.h"
#include "cobalt/platform/debug_assert.h"
#include "cobalt/runtime/error.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/**
 * @brief Internal dynamic array structure, hidden from public headers.
 * @details Defined only in this translation unit so users cannot access
 *          vector internals; they interact through cobalt_vector_t and its
 *          public API. A single layout definition avoids keeping two mirror
 *          structs in sync.
 */
struct cobalt_vector {
    cobalt_sequence_t base;       /**< Base sequence interface; must be first for polymorphic
                                     conversion to cobalt_sequence_t* */
    cobalt_allocator_t *alloc;    /**< Allocator owning items and this struct */
    void              **items;    /**< Backing array of non-owning element pointers */
    size_t              capacity; /**< Number of slots in items */
    size_t              size;     /**< Number of live elements */
};

_Static_assert(offsetof(cobalt_vector_t, base) == 0,
               "cobalt_vector_t::base must remain at offset 0 for interface casts");

/* ========================================================================= */
/* Sequence Interface specific implementation                                  */
/* ========================================================================= */

/**
 * @brief Get the sequence size (Sequence interface implementation)
 * @param self Sequence base class pointer
 * @return Number of elements in the dynamic array
 */
static size_t vector_size_seq(cobalt_sequence_t *self)
{
    cobalt_vector_t *vec = (cobalt_vector_t *)self;
    return vec->size;
}

/**
 * @brief Check if the sequence is empty (Sequence interface implementation)
 * @param self Sequence base class pointer
 * @return Returns 1 if empty, 0 otherwise
 */
static int vector_is_empty_seq(cobalt_sequence_t *self)
{
    cobalt_vector_t *vec = (cobalt_vector_t *)self;
    return vec->size == 0;
}

/**
 * @brief Add an element to the sequence (Sequence interface implementation)
 * @param self Sequence base class pointer
 * @param item Pointer to the element to be added
 *
 * When the capacity is insufficient, it will automatically expand using a 2x strategy.
 * If memory allocation fails, the COBALT_ERROR_OUT_OF_MEMORY error will be set.
 */
static int vector_push_internal(cobalt_vector_t *vec, void *item)
{
    // Check if expansion is needed
    if (vec->size >= vec->capacity) {
        // Capacity doubling strategy; if current capacity is 0, initially allocate 1.
        // Clamp so that new_cap * sizeof(void *) never wraps below SIZE_MAX.
        size_t max_cap = SIZE_MAX / sizeof(void *);
        size_t new_cap;
        if (vec->capacity == 0) {
            new_cap = 1;
        } else if (vec->capacity > max_cap / 2) {
            new_cap = max_cap;
        } else {
            new_cap = vec->capacity * 2;
        }
        void **new_items =
            (void **)vec->alloc->realloc(vec->alloc, vec->items, new_cap * sizeof(void *));
        if (!new_items) {
            cobalt_error_set(NULL, COBALT_ERROR_OUT_OF_MEMORY);
            return -1;
        }
        vec->items    = new_items;
        vec->capacity = new_cap;
    }
    // Add element and update size
    vec->items[vec->size++] = item;
    return 0;
}

/**
 * @brief Add an element to the sequence (Sequence interface implementation)
 * @param self Sequence base class pointer
 * @param item Pointer to the element to be added
 *
 * Thin wrapper over vector_push_internal. The Sequence interface slot is
 * void-returning (ABI), so failures are signaled via cobalt_error_set and
 * are observable through the vector size (see cobalt_sequence_add).
 */
static void vector_add_seq(cobalt_sequence_t *self, void *item)
{
    (void)vector_push_internal((cobalt_vector_t *)self, item);
}

/**
 * @brief Remove the specified element from the sequence (Sequence interface implementation)
 * @param self Sequence base class pointer
 * @param item Pointer to the element to be removed
 *
 * Linearly searches for the element to remove. If found, shifts all elements after it forward by
 * one position. Only removes the first matching element.
 */
static void vector_remove_seq(cobalt_sequence_t *self, void *item)
{
    cobalt_vector_t *vec = (cobalt_vector_t *)self;
    if (!vec || !item) {
        return;
    }

    // Iterate to find the target element
    for (size_t i = 0; i < vec->size; i++) {
        if (vec->items[i] == item) {
            // Move all elements after the target element forward to overwrite
            memmove(vec->items + i, vec->items + i + 1, (vec->size - i - 1) * sizeof(void *));
            vec->size--;
            return; // Only remove the first match
        }
    }
}

/**
 * @brief Get the iterator of the sequence (Sequence interface implementation)
 * @param self Sequence base class pointer
 * @return Returns a pointer to the newly created iterator
 */
static void *vector_get_at_index_seq(cobalt_sequence_t *self, size_t index)
{
    cobalt_vector_t *vec = (cobalt_vector_t *)self;
    if (index >= vec->size) {
        return NULL;
    }
    return vec->items[index];
}

static cobalt_iterator_t *vector_iterator_seq(cobalt_sequence_t *self)
{
    cobalt_vector_t *vec = (cobalt_vector_t *)self;
    return cobalt_iterator_new((cobalt_sequence_t *)vec);
}

/* ========================================================================= */
/* Dynamic array (Vector) public API implementation                          */
/* ========================================================================= */

/**
 * @brief Create a new dynamic array
 */
cobalt_vector_t *cobalt_vector_create(size_t initial_capacity)
{
    return cobalt_vector_create_with_allocator(initial_capacity, cobalt_allocator_get_system());
}

cobalt_vector_t *cobalt_vector_create_with_allocator(size_t              initial_capacity,
                                                     cobalt_allocator_t *alloc)
{
    if (!alloc) {
        return NULL;
    }
    cobalt_vector_t *vec = (cobalt_vector_t *)alloc->alloc(alloc, sizeof(cobalt_vector_t));
    if (!vec) {
        return NULL;
    }
    vec->alloc = alloc;
    if (initial_capacity > SIZE_MAX / sizeof(void *)) {
        alloc->free(alloc, vec);
        return NULL;
    }
    vec->items =
        initial_capacity > 0 ? alloc->alloc(alloc, initial_capacity * sizeof(void *)) : NULL;
    vec->capacity = initial_capacity;
    vec->size     = 0;

    /* Initialize the method table for the sequence (Sequence) interface */
    vec->base.size         = vector_size_seq;
    vec->base.is_empty     = vector_is_empty_seq;
    vec->base.add          = vector_add_seq;
    vec->base.remove       = vector_remove_seq;
    vec->base.iterator     = vector_iterator_seq;
    vec->base.get_at_index = vector_get_at_index_seq;

    return (cobalt_vector_t *)vec;
}

/**
 * @brief Destroy a dynamic array
 */
void cobalt_vector_destroy(cobalt_vector_t *vec)
{
    if (vec) {
        cobalt_vector_t *impl = (cobalt_vector_t *)vec;
        impl->alloc->free(impl->alloc, impl->items);
        impl->alloc->free(impl->alloc, impl);
    }
}

/**
 * @brief Add an element to the end of the dynamic array
 */
int cobalt_vector_push(cobalt_vector_t *vec, void *item)
{
    COBALT_CHECK(COBALT_DEBUG_INVALID_ARG, vec != NULL, "null vector");
    if (!vec) {
        cobalt_error_set(NULL, COBALT_ERROR_INVALID_ARGUMENT);
        return -1;
    }
    // Reuse the sequence interface addition logic.
    // The cast is safe: cobalt_vector_t and struct cobalt_vector
    // share the same cobalt_sequence_t base at offset 0.
    return vector_push_internal((cobalt_vector_t *)vec, item);
}

/**
 * @brief Get the element at the specified index
 */
void *cobalt_vector_get(const cobalt_vector_t *vec, size_t index)
{
    COBALT_CHECK(COBALT_DEBUG_INVALID_ARG, vec != NULL, "null vector");
    if (!vec) {
        cobalt_error_set(NULL, COBALT_ERROR_INVALID_ARGUMENT);
        return NULL;
    }
    cobalt_vector_t *impl = (cobalt_vector_t *)vec;
    COBALT_CHECK(COBALT_DEBUG_BOUNDS, index < impl->size, "index out of bounds");
    if (index >= impl->size) {
        cobalt_error_set(NULL, COBALT_ERROR_OUT_OF_BOUNDS);
        return NULL;
    }
    return impl->items[index];
}
void *cobalt_vector_get_unchecked(const cobalt_vector_t *vec, size_t index)
{
    cobalt_vector_t *impl = (cobalt_vector_t *)vec;
    return impl->items[index];
}

/**
 * @brief Set the element at the specified index
 */
int cobalt_vector_set(cobalt_vector_t *vec, size_t index, void *item)
{
    COBALT_CHECK(COBALT_DEBUG_INVALID_ARG, vec != NULL, "null vector");
    COBALT_CHECK(
        COBALT_DEBUG_BOUNDS, !vec || index < ((cobalt_vector_t *)vec)->size, "index out of bounds");
    if (!vec || index >= ((cobalt_vector_t *)vec)->size) {
        cobalt_error_set(NULL, COBALT_ERROR_INVALID_ARGUMENT);
        return -1;
    }
    ((cobalt_vector_t *)vec)->items[index] = item;
    return 0;
}

/**
 * @brief Remove the element at the specified index
 */
void cobalt_vector_remove_at(cobalt_vector_t *vec, size_t index)
{
    COBALT_CHECK(
        COBALT_DEBUG_BOUNDS, !vec || index < ((cobalt_vector_t *)vec)->size, "index out of bounds");
    if (!vec || index >= ((cobalt_vector_t *)vec)->size) {
        return;
    }
    cobalt_vector_t *impl = (cobalt_vector_t *)vec;
    memmove(
        impl->items + index, impl->items + index + 1, (impl->size - index - 1) * sizeof(void *));
    impl->size--;
}

/**
 * @brief Get the number of elements currently stored in the dynamic array
 */
size_t cobalt_vector_size(const cobalt_vector_t *vec)
{
    return vec ? ((cobalt_vector_t *)vec)->size : 0;
}

/**
 * @brief Check if the dynamic array is empty
 */
int cobalt_vector_is_empty(const cobalt_vector_t *vec)
{
    return vec && ((cobalt_vector_t *)vec)->size == 0;
}
/**
 * @brief Get the current capacity of the dynamic array
 */
size_t cobalt_vector_capacity(const cobalt_vector_t *vec)
{
    return vec ? ((cobalt_vector_t *)vec)->capacity : 0;
}

/**
 * @brief Reserve capacity for at least n elements
 */
int cobalt_vector_reserve(cobalt_vector_t *vec, size_t n)
{
    if (!vec) {
        return -1;
    }
    cobalt_vector_t *impl = (cobalt_vector_t *)vec;
    if (impl->capacity >= n) {
        return 0;
    }
    if (n > SIZE_MAX / sizeof(void *)) {
        return -1;
    }
    void *new_items = impl->alloc->realloc(impl->alloc, impl->items, n * sizeof(void *));
    if (!new_items) {
        return -1;
    }
    impl->items    = new_items;
    impl->capacity = n;
    return 0;
}

/**
 * @brief Shrink capacity to match current size
 */
int cobalt_vector_shrink_to_fit(cobalt_vector_t *vec)
{
    if (!vec) {
        return -1;
    }
    cobalt_vector_t *impl = (cobalt_vector_t *)vec;
    if (impl->capacity <= impl->size) {
        return 0;
    }
    size_t new_cap = impl->size;
    if (new_cap == 0) {
        impl->alloc->free(impl->alloc, impl->items);
        impl->items    = NULL;
        impl->capacity = 0;
        return 0;
    }
    void *new_items = impl->alloc->alloc(impl->alloc, new_cap * sizeof(void *));
    if (!new_items) {
        return -1;
    }
    if (impl->items && impl->size > 0) {
        memcpy(new_items, impl->items, impl->size * sizeof(void *));
    }
    impl->alloc->free(impl->alloc, impl->items);
    impl->items    = new_items;
    impl->capacity = new_cap;
    return 0;
}
