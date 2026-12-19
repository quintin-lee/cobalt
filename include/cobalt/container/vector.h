#ifndef COBALT_VECTOR_H
#define COBALT_VECTOR_H

/**
 * @file vector.h
 * @brief Dynamic array (Vector) container
 *
 * Provides a sequential container based on a dynamic array. It supports automatic expansion,
 * and implements the cobalt_sequence_t interface, allowing polymorphic sequence operations.
 */

#include "cobalt/interface/sequence.h"
#include "cobalt/memory/allocator.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Opaque type definition for the dynamic array structure.
 * @details The internal layout is defined in vector.c; users must interact
 *          with vectors only through the public API functions.
 */
typedef struct cobalt_vector cobalt_vector_t;

/**
 * @defgroup vector_api Dynamic array operation interfaces
 * @{
 */

/**
 * @brief Create a new dynamic array
 *
 * @param initial_capacity Initially allocated capacity. If 0, no initial array memory is allocated
 * by default.
 * @return Returns a pointer to the newly created dynamic array on success; returns NULL if memory
 * allocation fails.
 */
cobalt_vector_t *cobalt_vector_create(size_t initial_capacity);
/**
 * @brief Create a dynamic array with a custom allocator
 *
 * Same as cobalt_vector_create() but uses the provided allocator
 * for all internal memory operations.
 * @param initial_capacity Initially allocated capacity. If 0, no initial array memory is allocated.
 * @param alloc            Custom allocator (must not be NULL)
 * @return Pointer to the newly created dynamic array, or NULL on failure
 */
cobalt_vector_t *cobalt_vector_create_with_allocator(size_t              initial_capacity,
                                                     cobalt_allocator_t *alloc);

/**
 * @brief Destroy a dynamic array and free its memory
 *
 * Frees the array memory inside the dynamic array as well as the structure itself.
 * @param vec Pointer to the dynamic array to be destroyed. If NULL, no action is taken.
 * @warning This operation only frees the memory of the container itself; it does not automatically
 * free the data pointed to by the element pointers stored in it.
 */
void cobalt_vector_destroy(cobalt_vector_t *vec);

/**
 * @brief Add an element to the end of the dynamic array
 *
 * @param vec Pointer to the target dynamic array
 * @param item Pointer to the element to be added
 * @return Returns 0 on success; returns -1 on failure (e.g., encountering a null pointer or memory
 * allocation failure).
 */
int cobalt_vector_push(cobalt_vector_t *vec, void *item);

/**
 * @brief Get the element at the specified index
 *
 * @param vec Pointer to the target dynamic array
 * @param index The index of the element to access (starting from 0)
 * @return Returns the element pointer at the specified position on success; returns NULL if vec is
 * empty or the index is out of bounds.
 */
void *cobalt_vector_get(const cobalt_vector_t *vec, size_t index);

/**
 * @brief Get the element at the specified index without bounds checking
 * @details Caller must ensure that @p vec is non-NULL and @p index is within
 *          [0, cobalt_vector_size(vec)). No NULL or bounds validation is
 *          performed; undefined behavior results from invalid input.
 *
 * @param vec Pointer to the target dynamic array
 * @param index The index of the element to access (starting from 0)
 * @return Returns the element pointer at the specified position.
 */
void *cobalt_vector_get_unchecked(const cobalt_vector_t *vec, size_t index);

/**
 * @brief Set the element at the specified index
 *
 * @param vec Pointer to the target dynamic array
 * @param index The index of the element to set (starting from 0)
 * @param item New element pointer
 * @return Returns 0 on success; if vec is empty or the index is out of bounds, returns -1 and sets
 * the corresponding error code.
 */
int cobalt_vector_set(cobalt_vector_t *vec, size_t index, void *item);

/**
 * @brief Get the number of elements currently stored in the dynamic array
 *
 * @param vec Pointer to the target dynamic array
 * @return The number of elements in the dynamic array. If vec is NULL, returns 0.
 */
size_t cobalt_vector_size(const cobalt_vector_t *vec);

/**
 * @brief Check if the dynamic array is empty
 *
 * @param vec Pointer to the target dynamic array
 * @return If the dynamic array is empty (i.e., size is 0), returns a non-zero value (1); otherwise
 * returns 0. If vec is NULL, also returns 0.

 * @note The container is **not thread-safe**. Concurrent access from
 *                multiple threads without external synchronization leads to
 *                data races and undefined behavior. Use a mutex or other
 *                synchronization primitive to protect shared containers.
 *                Reference-counted objects (@ref cobalt_object_t) use atomic
 *                operations and are thread-safe for ref-count operations.
 */
int cobalt_vector_is_empty(const cobalt_vector_t *vec);

/**
 * @brief Get the current capacity of the dynamic array
 * @param vec Pointer to the dynamic array
 * @return The allocated capacity (number of elements that can be held without reallocation).
 *         If vec is NULL, returns 0.
 */
size_t cobalt_vector_capacity(const cobalt_vector_t *vec);

/**
 * @brief Reserve capacity for at least n elements
 * @details If the current capacity is already >= n, this is a no-op.
 *          Otherwise, reallocates the internal array to hold at least n elements.
 * @param vec Pointer to the dynamic array
 * @param n   Minimum desired capacity
 * @return Returns 0 on success, -1 on failure (e.g., allocation failure)
 */
int cobalt_vector_reserve(cobalt_vector_t *vec, size_t n);

/**
 * @brief Remove the element at the specified index
 * @details Shifts all subsequent elements one position to the left.
 *          If index is out of bounds, no operation is performed.
 * @param vec Pointer to the target dynamic array
 * @param index The index of the element to remove
 */
void cobalt_vector_remove_at(cobalt_vector_t *vec, size_t index);

/**
 * @brief Shrink capacity to match current size
 * @details Reduces the internal allocation to hold exactly the current number of elements,
 *          freeing any unused capacity. If size is 0, frees the internal array entirely.
 * @param vec Pointer to the dynamic array
 * @return Returns 0 on success, -1 on failure
 */
int cobalt_vector_shrink_to_fit(cobalt_vector_t *vec);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* COBALT_VECTOR_H */
