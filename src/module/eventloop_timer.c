/**
 * @file eventloop_timer.c
 * @brief Hierarchical timing wheel, timer table and timer API implementation
 */

#define _POSIX_C_SOURCE 200112L
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "eventloop_internal.h"

/* -------------------------------------------------------------------------- */
/* Timing Wheel and Timer Table Operations                                    */
/* -------------------------------------------------------------------------- */
/**
 * @brief Return a pointer to the slot at the specified wheel level and index.
 */
static inline timer_slot_t *
wheel_get_slot(cobalt_timing_wheel_t *wheel, uint8_t level, uint8_t slot)
{
    if (level == 0) {
        return &wheel->slots_l0[slot];
    }
    if (level <= 3) {
        return &wheel->slots_ln[level - 1][slot];
    }
    return NULL;
}

/**
 * @brief Append an intrusive timer node to the tail of a slot list.
 */
static void slot_append(timer_slot_t *slot, cobalt_timer_node_t *node)
{
    node->next = NULL;
    node->prev = slot->tail;
    if (slot->tail) {
        slot->tail->next = node;
    } else {
        slot->head = node;
    }
    slot->tail = node;
}

/**
 * @brief Unlink an intrusive timer node from a slot list in O(1).
 */
static void slot_remove(timer_slot_t *slot, cobalt_timer_node_t *node)
{
    if (node->prev) {
        node->prev->next = node->next;
    } else {
        slot->head = node->next;
    }
    if (node->next) {
        node->next->prev = node->prev;
    } else {
        slot->tail = node->prev;
    }
    node->prev = NULL;
    node->next = NULL;
}

/**
 * @brief Thomas Wang's 64-bit integer mix hash function.
 */
static inline uint64_t timer_hash64(uint64_t key)
{
    key = (~key) + (key << 21);
    key = key ^ (key >> 24);
    key = (key + (key << 3)) + (key << 8);
    key = key ^ (key >> 14);
    key = (key + (key << 2)) + (key << 4);
    key = key ^ (key >> 28);
    key = key + (key << 31);
    return key;
}

/**
 * @brief Insert or update a timer node in the O(1) hash table.
 */
static int timer_table_insert(cobalt_eventloop_t  *loop,
                              timer_table_t       *table,
                              uint64_t             timer_id,
                              cobalt_timer_node_t *node)
{
    if (table->capacity == 0 || table->count * 10 >= table->capacity * 7) {
        size_t new_cap;
        if (table->capacity == 0) {
            new_cap = 64;
        } else if (table->capacity >= COBALT_TIMER_TABLE_MAX_CAP) {
            new_cap = table->capacity; /* capped: retry same size; OOM -> -1 */
        } else {
            new_cap = table->capacity * 2 > COBALT_TIMER_TABLE_MAX_CAP ? COBALT_TIMER_TABLE_MAX_CAP
                                                                       : table->capacity * 2;
        }
        timer_table_entry_t *new_entries = (timer_table_entry_t *)loop->alloc->alloc(
            loop->alloc, sizeof(timer_table_entry_t) * new_cap);
        if (!new_entries) {
            return -1;
        }
        memset(new_entries, 0, sizeof(timer_table_entry_t) * new_cap);

        for (size_t i = 0; i < table->capacity; i++) {
            if (table->entries[i].node != NULL) {
                size_t idx = (size_t)(timer_hash64(table->entries[i].timer_id) & (new_cap - 1));
                while (new_entries[idx].node != NULL) {
                    idx = (idx + 1) & (new_cap - 1);
                }
                new_entries[idx] = table->entries[i];
            }
        }
        if (table->entries) {
            loop->alloc->free(loop->alloc, table->entries);
        }
        table->entries  = new_entries;
        table->capacity = new_cap;
    }

    size_t mask = table->capacity - 1;
    size_t idx  = (size_t)(timer_hash64(timer_id) & mask);
    while (table->entries[idx].node != NULL) {
        if (table->entries[idx].timer_id == timer_id) {
            table->entries[idx].node = node;
            return 0;
        }
        idx = (idx + 1) & mask;
    }
    table->entries[idx].timer_id = timer_id;
    table->entries[idx].node     = node;
    table->count++;
    return 0;
}

/**
 * @brief Find a timer node by its id in O(1).
 */
static cobalt_timer_node_t *timer_table_find(const timer_table_t *table, uint64_t timer_id)
{
    if (!table->entries || table->count == 0) {
        return NULL;
    }
    size_t mask = table->capacity - 1;
    size_t idx  = (size_t)(timer_hash64(timer_id) & mask);
    while (table->entries[idx].node != NULL) {
        if (table->entries[idx].timer_id == timer_id) {
            return table->entries[idx].node;
        }
        idx = (idx + 1) & mask;
    }
    return NULL;
}

/**
 * @brief Remove a timer entry from the hash table using backward-shift deletion.
 */
static void timer_table_remove(timer_table_t *table, uint64_t timer_id)
{
    if (!table->entries || table->count == 0) {
        return;
    }
    size_t mask = table->capacity - 1;
    size_t idx  = (size_t)(timer_hash64(timer_id) & mask);
    while (table->entries[idx].node != NULL) {
        if (table->entries[idx].timer_id == timer_id) {
            size_t curr = idx;
            size_t next = (curr + 1) & mask;
            while (table->entries[next].node != NULL) {
                size_t natural   = (size_t)(timer_hash64(table->entries[next].timer_id) & mask);
                int    can_shift = 0;
                if (next > curr) {
                    if (natural <= curr || natural > next) {
                        can_shift = 1;
                    }
                } else {
                    if (natural <= curr && natural > next) {
                        can_shift = 1;
                    }
                }
                if (can_shift) {
                    table->entries[curr] = table->entries[next];
                    curr                 = next;
                }
                next = (next + 1) & mask;
            }
            table->entries[curr].node     = NULL;
            table->entries[curr].timer_id = 0;
            table->count--;
            return;
        }
        idx = (idx + 1) & mask;
    }
}

/**
 * @brief Release hash table storage.
 */
static void timer_table_destroy(cobalt_allocator_t *alloc, timer_table_t *table)
{
    if (table->entries) {
        alloc->free(alloc, table->entries);
        table->entries  = NULL;
        table->capacity = 0;
        table->count    = 0;
    }
}

/**
 * @brief Insert a timer node into the appropriate wheel level and slot.
 */
static void wheel_insert_node(cobalt_eventloop_t *loop, cobalt_timer_node_t *node)
{
    uint64_t cur = loop->wheel.wheel_time_ms;
    uint64_t exp = node->expire_time_ms;

    if (exp <= cur) {
        uint8_t slot = (uint8_t)(cur & COBALT_TW_L0_MASK);
        node->level  = 0;
        node->slot   = slot;
        slot_append(&loop->wheel.slots_l0[slot], node);
        return;
    }

    uint64_t delta = exp - cur;

    if (delta < (1ULL << COBALT_TW_L0_BITS)) {
        /* Level 0: 0..255 ms */
        uint8_t slot = (uint8_t)(exp & COBALT_TW_L0_MASK);
        node->level  = 0;
        node->slot   = slot;
        slot_append(&loop->wheel.slots_l0[slot], node);
    } else if (delta < (1ULL << COBALT_TW_L2_SHIFT)) {
        /* Level 1: 256 ms .. 16383 ms (shift 8) */
        uint8_t slot = (uint8_t)((exp >> COBALT_TW_L1_SHIFT) & COBALT_TW_LN_MASK);
        node->level  = 1;
        node->slot   = slot;
        slot_append(&loop->wheel.slots_ln[0][slot], node);
    } else if (delta < (1ULL << COBALT_TW_L3_SHIFT)) {
        /* Level 2: ~16.38 s .. ~17.47 min (shift 14) */
        uint8_t slot = (uint8_t)((exp >> COBALT_TW_L2_SHIFT) & COBALT_TW_LN_MASK);
        node->level  = 2;
        node->slot   = slot;
        slot_append(&loop->wheel.slots_ln[1][slot], node);
    } else {
        /* Level 3: ~17.47 min .. ~18.64 hours (shift 20) */
        uint8_t slot = (uint8_t)((exp >> COBALT_TW_L3_SHIFT) & COBALT_TW_LN_MASK);
        node->level  = 3;
        node->slot   = slot;
        slot_append(&loop->wheel.slots_ln[2][slot], node);
    }
}

/**
 * @brief Cascade all timers in a higher-level slot down into lower levels.
 */
static void cascade_level(cobalt_eventloop_t *loop, uint8_t level, uint8_t slot)
{
    if (level < 1 || level > 3) {
        return;
    }
    timer_slot_t        *s    = &loop->wheel.slots_ln[level - 1][slot];
    cobalt_timer_node_t *node = s->head;
    s->head                   = NULL;
    s->tail                   = NULL;

    while (node) {
        cobalt_timer_node_t *next = node->next;
        node->prev                = NULL;
        node->next                = NULL;
        wheel_insert_node(loop, node);
        node = next;
    }
}

/**
 * @brief Fire all due timers in a Level 0 slot.
 */
static void process_slot_timers(cobalt_eventloop_t *loop, uint8_t slot_idx)
{
    timer_slot_t        *s    = &loop->wheel.slots_l0[slot_idx];
    cobalt_timer_node_t *node = s->head;
    s->head                   = NULL;
    s->tail                   = NULL;

    while (node) {
        cobalt_timer_node_t *next = node->next;
        node->prev                = NULL;
        node->next                = NULL;

        if (node->active && !node->deleted) {
            uint64_t        timer_id  = node->timer_id;
            timer_handler_t cb        = node->callback;
            void           *user_data = node->user_data;
            uint64_t        interval  = node->interval_ms;

            node->firing = true;
            if (cb) {
                cb(timer_id, user_data);
            }
            node->firing = false;

            if (interval > 0 && node->active && !node->deleted) {
                node->expire_time_ms += interval;
                if (node->expire_time_ms <= loop->wheel.wheel_time_ms) {
                    node->expire_time_ms = loop->wheel.wheel_time_ms + interval;
                }
                wheel_insert_node(loop, node);
            } else {
                if (!node->deleted) {
                    timer_table_remove(&loop->timer_table, timer_id);
                    loop->timer_count--;
                }
                loop->alloc->free(loop->alloc, node);
            }
        } else {
            if (!node->deleted) {
                timer_table_remove(&loop->timer_table, node->timer_id);
                loop->timer_count--;
            }
            loop->alloc->free(loop->alloc, node);
        }

        node = next;
    }
}

/**
 * @brief Advance the timing wheel tick-by-tick up to target_time_ms.
 */
void cobalt_eventloop_wheel_advance(cobalt_eventloop_t *loop, uint64_t target_time_ms)
{
    while (loop->wheel.wheel_time_ms < target_time_ms) {
        loop->wheel.wheel_time_ms++;
        uint64_t cur    = loop->wheel.wheel_time_ms;
        uint8_t  l0_idx = (uint8_t)(cur & COBALT_TW_L0_MASK);

        /* Cascading from higher levels at wrap boundaries */
        if (l0_idx == 0) {
            uint8_t l1_idx = (uint8_t)((cur >> COBALT_TW_L1_SHIFT) & COBALT_TW_LN_MASK);
            cascade_level(loop, 1, l1_idx);

            if (l1_idx == 0) {
                uint8_t l2_idx = (uint8_t)((cur >> COBALT_TW_L2_SHIFT) & COBALT_TW_LN_MASK);
                cascade_level(loop, 2, l2_idx);

                if (l2_idx == 0) {
                    uint8_t l3_idx = (uint8_t)((cur >> COBALT_TW_L3_SHIFT) & COBALT_TW_LN_MASK);
                    cascade_level(loop, 3, l3_idx);
                }
            }
        }

        process_slot_timers(loop, l0_idx);
    }
}

/**
 * @brief Compute how long the backend may block before the next timer fires.
 *
 * @param loop Event loop owning the timing wheel.
 * @param now Current time, or NULL to sample the monotonic clock.
 * @return Milliseconds to wait; never negative.
 */
#ifndef _WIN32
int cobalt_eventloop_calculate_timeout_ms(const cobalt_eventloop_t *loop,
                                          const struct timespec    *now)
{
    if (loop->timer_count == 0) {
        return COBALT_EVENTLOOP_TIMEOUT_MS;
    }

    uint64_t now_ms;
    if (now) {
        now_ms = (uint64_t)now->tv_sec * 1000ULL + (uint64_t)now->tv_nsec / 1000000ULL;
    } else {
        struct timespec ts;
        get_time_now(&ts);
        now_ms = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
    }

    /* Scan Level 0 for the nearest non-empty slot */
    for (uint32_t offset = 1; offset <= COBALT_TW_L0_SIZE; offset++) {
        uint8_t slot = (uint8_t)((loop->wheel.wheel_time_ms + offset) & COBALT_TW_L0_MASK);
        if (loop->wheel.slots_l0[slot].head != NULL) {
            uint64_t target_ms = loop->wheel.wheel_time_ms + offset;
            if (target_ms <= now_ms) {
                return 0;
            }
            int diff = (int)(target_ms - now_ms);
            return diff < COBALT_EVENTLOOP_TIMEOUT_MS ? diff : COBALT_EVENTLOOP_TIMEOUT_MS;
        }
    }

    /* Level 0 is empty: wait at most default short timeout */
    return COBALT_EVENTLOOP_TIMEOUT_MS;
}
#endif

/**
 * @brief Arm a one-shot or repeating timer on the loop.
 *
 * @param loop Event loop owning the timing wheel.
 * @param timeout_ms Delay before the first firing.
 * @param interval_ms Repeat period; zero makes the timer one-shot.
 * @param callback Handler invoked with the timer id on each firing.
 * @param user_data Opaque value passed to the handler.
 * @return Nonzero timer id on success, 0 on invalid arguments or failure.
 */
uint64_t cobalt_eventloop_add_timer(cobalt_eventloop_t  *loop,
                                    cobalt_timeout_ms_t  timeout_ms,
                                    cobalt_interval_ms_t interval_ms,
                                    timer_handler_t      callback,
                                    void                *user_data)
{
    if (!loop || !callback) {
        return 0;
    }

    uint64_t timer_id = ++loop->next_timer_id;
    if (timer_id == 0) {
        timer_id = ++loop->next_timer_id;
    }

    cobalt_timer_node_t *node =
        (cobalt_timer_node_t *)loop->alloc->alloc(loop->alloc, sizeof(cobalt_timer_node_t));
    if (!node) {
        return 0;
    }
    memset(node, 0, sizeof(cobalt_timer_node_t));

    node->timer_id    = timer_id;
    node->interval_ms = interval_ms;
    node->callback    = callback;
    node->user_data   = user_data;
    node->active      = true;
    node->firing      = false;
    node->deleted     = false;

    struct timespec ts;
    get_time_now(&ts);
    uint64_t now_ms = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;

    uint64_t base_time =
        (now_ms > loop->wheel.wheel_time_ms) ? now_ms : (loop->wheel.wheel_time_ms + 1);
    node->expire_time_ms = base_time + timeout_ms;

    if (timer_table_insert(loop, &loop->timer_table, timer_id, node) != 0) {
        loop->alloc->free(loop->alloc, node);
        return 0;
    }

    wheel_insert_node(loop, node);
    loop->timer_count++;
    return timer_id;
}

/**
 * @brief Cancel a timer and release its entry in O(1) time.
 *
 * @param loop Event loop owning the timing wheel.
 * @param timer_id Id returned by add_timer.
 * @return 0 on success, -1 when the id is not found.
 */
int cobalt_eventloop_del_timer(cobalt_eventloop_t *loop, uint64_t timer_id)
{
    if (!loop || timer_id == 0) {
        return -1;
    }

    cobalt_timer_node_t *node = timer_table_find(&loop->timer_table, timer_id);
    if (!node) {
        return -1;
    }

    timer_table_remove(&loop->timer_table, timer_id);
    loop->timer_count--;

    if (node->firing) {
        node->deleted = true;
        node->active  = false;
        return 0;
    }

    timer_slot_t *s = wheel_get_slot(&loop->wheel, node->level, node->slot);
    if (s) {
        slot_remove(s, node);
    }
    loop->alloc->free(loop->alloc, node);
    return 0;
}

void cobalt_eventloop_timers_destroy(cobalt_eventloop_t *loop)
{
    /* Free all pending timers in the timing wheel */
    for (int i = 0; i < COBALT_TW_L0_SIZE; i++) {
        cobalt_timer_node_t *node = loop->wheel.slots_l0[i].head;
        while (node) {
            cobalt_timer_node_t *next = node->next;
            loop->alloc->free(loop->alloc, node);
            node = next;
        }
    }
    for (int lvl = 0; lvl < 3; lvl++) {
        for (int i = 0; i < COBALT_TW_LN_SIZE; i++) {
            cobalt_timer_node_t *node = loop->wheel.slots_ln[lvl][i].head;
            while (node) {
                cobalt_timer_node_t *next = node->next;
                loop->alloc->free(loop->alloc, node);
                node = next;
            }
        }
    }
    timer_table_destroy(loop->alloc, &loop->timer_table);
}
