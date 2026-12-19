/**
 * @file threadpool_chase_lev.c
 * @brief Test-accessible wrappers for the Chase-Lev work-stealing deque
 */

#include "threadpool_internal.h"

/* -------------------------------------------------------------------------- */
/* Test-accessible Helpers for Chase-Lev Deque Verification                  */
/* -------------------------------------------------------------------------- */

int cobalt_test_chase_lev_init(void **deque_out, size_t capacity)
{
    chase_lev_deque_t *q = (chase_lev_deque_t *)malloc(sizeof(chase_lev_deque_t));
    if (!q) {
        return -1;
    }
    if (chase_lev_init(q, capacity, NULL) != 0) {
        free(q);
        return -1;
    }
    *deque_out = q;
    return 0;
}

void cobalt_test_chase_lev_destroy(void *deque_ptr)
{
    if (deque_ptr) {
        chase_lev_deque_t *q = (chase_lev_deque_t *)deque_ptr;
        chase_lev_destroy(q, NULL);
        free(q);
    }
}

int cobalt_test_chase_lev_push(void *deque_ptr, void (*fn)(void *), void *arg)
{
    chase_lev_deque_t *q    = (chase_lev_deque_t *)deque_ptr;
    cobalt_task_t      task = {.fn = fn, .arg = arg};
    return chase_lev_push(q, task);
}

int cobalt_test_chase_lev_pop(void *deque_ptr, void (**out_fn)(void *), void **out_arg)
{
    chase_lev_deque_t *q = (chase_lev_deque_t *)deque_ptr;
    cobalt_task_t      task;
    if (chase_lev_pop(q, &task) == 0) {
        if (out_fn) {
            *out_fn = task.fn;
        }
        if (out_arg) {
            *out_arg = task.arg;
        }
        return 0;
    }
    return -1;
}

int cobalt_test_chase_lev_steal(void *deque_ptr, void (**out_fn)(void *), void **out_arg)
{
    chase_lev_deque_t *q = (chase_lev_deque_t *)deque_ptr;
    cobalt_task_t      task;
    if (chase_lev_steal(q, &task) == 0) {
        if (out_fn) {
            *out_fn = task.fn;
        }
        if (out_arg) {
            *out_arg = task.arg;
        }
        return 0;
    }
    return -1;
}

size_t cobalt_test_chase_lev_size(void *deque_ptr)
{
    return deque_ptr ? chase_lev_size((const chase_lev_deque_t *)deque_ptr) : 0;
}
