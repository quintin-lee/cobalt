#ifndef COBALT_SEQUENCE_H
#define COBALT_SEQUENCE_H

/**
 * @file sequence.h
 * @brief Sequence (ordered collection) interface
 *
 * Defines a generic abstract interface for collections with ordered characteristics (such as lists,
 * vectors, etc.).
 */

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @defgroup Sequence Sequence Interface Module
 * @{
 */

/**
 * @brief Sequence abstract type
 */
typedef struct cobalt_sequence cobalt_sequence_t;

/**
 * @brief Iterator abstract type forward declaration
 */
typedef struct cobalt_iterator cobalt_iterator_t;

/**
 * @brief Sequence structure definition (interface polymorphism)
 * @details Defines standard operations such as size query, element addition/removal, and iterator.
 * @note This interface does not provide indexed access (use container-specific APIs like
 *       cobalt_list_get or cobalt_vector_get for that); sequences are intentionally
 * position-agnostic. retrieval
 */
struct cobalt_sequence {
    /**
     * @brief Get the number of elements in the sequence
     * @param self Sequence instance pointer
     * @return The number of elements in the sequence
     */
    size_t (*size)(cobalt_sequence_t *self);

    /**
     * @brief Check if the sequence is empty
     * @param self Sequence instance pointer
     * @return Non-zero (1) if the sequence is empty, 0 otherwise
     */
    int (*is_empty)(cobalt_sequence_t *self);

    /**
     * @brief Add an element to the sequence
     * @param self Sequence instance pointer
     * @param item Pointer to the element to add
     * @note Kept as void (*)(...) for stable ABI. Failure is reported by the
     *       cobalt_sequence_add() wrapper via size comparison, so backends
     *       MUST leave size unchanged when the add fails (allocation errors
     *       remain visible through cobalt_error_set()).
     */
    void (*add)(cobalt_sequence_t *self, void *item);

    /**
     * @brief Remove a specified element from the sequence
     * @param self Sequence instance pointer
     * @param item Pointer to the element to remove
     */
    void (*remove)(cobalt_sequence_t *self, void *item);

    /**
     * @brief Get an iterator for traversing this sequence
     * @param self Sequence instance pointer
     * @return Returns a pointer to the iterator instance on success, or NULL on failure
     */
    cobalt_iterator_t *(*iterator)(cobalt_sequence_t *self);

    /**
     * @brief Get element at the specified index
     * @param self Sequence instance pointer
     * @param index Zero-based index
     * @return Pointer to the element, or NULL if index is out of bounds
     */
    void *(*get_at_index)(cobalt_sequence_t *self, size_t index);
};

_Static_assert(offsetof(cobalt_sequence_t, size) == 0,
               "cobalt_sequence_t vtable must start with the size slot at offset 0");

/**
 * @brief Create a sequence instance
 * @param initial_capacity The initial capacity of the sequence
 * @return Returns a pointer to the newly created sequence on success, or NULL on failure
 * @note Memory needs to be freed using cobalt_sequence_destroy()
 */
cobalt_sequence_t *cobalt_sequence_create(size_t initial_capacity);

/**
 * @brief Destroy a sequence instance
 * @param seq Pointer to the sequence to be destroyed
 */
void cobalt_sequence_destroy(cobalt_sequence_t *seq);

/**
 * @brief Get the number of elements (convenience wrapper)
 * @param seq Sequence instance
 * @return Number of elements, or 0 if seq is NULL
 */
size_t cobalt_sequence_size(cobalt_sequence_t *seq);

/**
 * @brief Check if the sequence is empty (convenience wrapper)
 * @param seq Sequence instance
 * @return Non-zero if empty, 0 otherwise
 */
int cobalt_sequence_is_empty(cobalt_sequence_t *seq);

/**
 * @brief Add an element to the sequence (convenience wrapper)
 * @param seq Sequence instance
 * @param item Element to add
 * @return 0 on success, -1 on failure
 * @note Backend failure is detected by comparing size before/after the call
 *       (same technique as cobalt_sequence_remove), since the backend `add`
 *       slot returns void for ABI stability.
 * @note Not thread-safe: the size comparison races if another thread mutates
 *       the sequence concurrently. For concurrent use, guard externally or use
 *       the thread-safe wrappers (cobalt_tsvector_t, cobalt_tslist_t).
 */
int cobalt_sequence_add(cobalt_sequence_t *seq, void *item);

/**
 * @brief Remove an element by pointer equality (convenience wrapper)
 * @param seq Sequence instance
 * @param item Element to remove
 * @return 0 on success, -1 if not found
 */
int cobalt_sequence_remove(cobalt_sequence_t *seq, void *item);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* COBALT_SEQUENCE_H */
