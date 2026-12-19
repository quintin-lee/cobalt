/**
 * @file eventloop_internal.h
 * @brief Private event loop state shared by the event loop implementation files
 */

#ifndef COBALT_MODULE_EVENTLOOP_INTERNAL_H
#define COBALT_MODULE_EVENTLOOP_INTERNAL_H

#include "cobalt/container/lfqueue.h"
#include "cobalt/memory/allocator.h"
#include "cobalt/module/eventloop.h"
#include "cobalt/platform/thread.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#ifndef _WIN32
#include <poll.h>
#endif

#ifdef __linux__
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#elif __APPLE__
#include <sys/event.h>
#include <sys/socket.h>
#include <sys/un.h>
#elif defined(_WIN32)
/* MinGW does not provide poll.h; Windows backend is not supported. */
#ifndef POLLIN
#define POLLIN 0x0001
#endif
#ifndef POLLOUT
#define POLLOUT 0x0004
#endif
#ifndef POLLERR
#define POLLERR 0x0008
#endif
#ifndef POLLNVAL
#define POLLNVAL 0x0020
#endif
#else
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#endif

#define COBALT_EVENTLOOP_DEFAULT_CAPACITY 16
#define COBALT_EVENTLOOP_TIMEOUT_MS 10
#define COBALT_SIGNAL_RING_SIZE 64
#define COBALT_MILLIS_PER_SEC 1000ULL
#define COBALT_NANOS_PER_MILLI 1000000ULL
#define COBALT_NANOS_PER_SEC 1000000000LL

#define COBALT_TW_L0_BITS 8
#define COBALT_TW_L0_SIZE (1 << COBALT_TW_L0_BITS) /* 256 */
#define COBALT_TW_L0_MASK (COBALT_TW_L0_SIZE - 1)

#define COBALT_TW_LN_BITS 6
#define COBALT_TW_LN_SIZE (1 << COBALT_TW_LN_BITS) /* 64 */
#define COBALT_TW_LN_MASK (COBALT_TW_LN_SIZE - 1)

#define COBALT_TW_L1_SHIFT 8
#define COBALT_TW_L2_SHIFT 14
#define COBALT_TW_L3_SHIFT 20

#define COBALT_EVENTLOOP_DEFAULT_POST_CAPACITY 65536

/**
 * @brief Posted task wrapper stored in post_queue
 */
typedef struct {
    cobalt_loop_task_fn_t fn;
    void                 *arg;
} cobalt_post_task_t;

/**
 * @brief Intrusive timer node stored in the hierarchical timing wheel
 */
typedef struct cobalt_timer_node {
    uint64_t                  timer_id;       /**< Unique id returned to the caller */
    uint64_t                  expire_time_ms; /**< Monotonic target fire time in ms */
    uint64_t                  interval_ms;    /**< Repeat interval (0 for one-shot) */
    timer_handler_t           callback;       /**< Function invoked on expiry */
    void                     *user_data;      /**< Opaque callback argument */
    struct cobalt_timer_node *prev;           /**< Doubly-linked slot list prev */
    struct cobalt_timer_node *next;           /**< Doubly-linked slot list next */
    uint8_t                   level;          /**< Current timing wheel level (0..3) */
    uint8_t                   slot;           /**< Current slot index within level */
    bool                      active;         /**< True while the timer is armed */
    bool                      firing;         /**< True while callback is executing */
    bool                      deleted;        /**< True if cancelled during callback */
} cobalt_timer_node_t;

/**
 * @brief Doubly-linked list head/tail for each slot
 */
typedef struct {
    cobalt_timer_node_t *head;
    cobalt_timer_node_t *tail;
} timer_slot_t;

/**
 * @brief 4-level Hierarchical Timing Wheel structure
 */
typedef struct {
    timer_slot_t slots_l0[COBALT_TW_L0_SIZE];
    timer_slot_t slots_ln[3][COBALT_TW_LN_SIZE];
    uint64_t     wheel_time_ms;
} cobalt_timing_wheel_t;

/**
 * @brief Hash table entry mapping timer_id -> cobalt_timer_node_t* for O(1) cancel
 */
typedef struct {
    uint64_t             timer_id;
    cobalt_timer_node_t *node;
} timer_table_entry_t;

/* Largest power-of-two timer table capacity. 2^30 * 16 bytes = 16 GiB; the
 * `new_cap - 1` probe mask stays a power of two. */
#define COBALT_TIMER_TABLE_MAX_CAP (1u << 30)

/**
 * @brief Open-addressing hash table for O(1) timer cancellation
 */
typedef struct {
    timer_table_entry_t *entries;
    size_t               capacity;
    size_t               count;
} timer_table_t;

/**
 * @brief File descriptor registration in the fd list
 */
typedef struct fd_entry {
    int              fd;        /**< Watched file descriptor */
    short            events;    /**< Subscribed event mask */
    fd_handler_t     callback;  /**< Function invoked on readiness */
    void            *user_data; /**< Opaque callback argument */
    struct fd_entry *next;      /**< Next registration in the list */
} fd_entry_t;

/* Signal handler table (signum -> callback + user_data) */
/**
 * @brief Signal handler table entry mapping one signal to its callback
 */
typedef struct {
    fd_handler_t callback;  /**< Function invoked on deferred dispatch */
    void        *user_data; /**< Opaque callback argument */
    int          signum;    /**< Signal number handled */
    int          active;    /**< Non-zero while the slot is registered */
} signal_handler_entry_t;

#define COBALT_MAX_SIGNAL_HANDLERS 32

/**
 * @brief Opaque event loop structure
 * @details Owns the platform wait handle (epoll/kqueue/poll), the fd list,
 *          the hierarchical timing wheel, and the signal dispatch table.
 */
struct cobalt_eventloop {
#ifdef __linux__
    int                 epoll_fd;
    struct epoll_event *epoll_events;
    int                 epoll_capacity;
#elif __APPLE__
    int            kq;
    int            kqueue_capacity;
    struct kevent *kqueue_events;
#elif defined(_WIN32)
    /* No backend fields for unsupported Windows port */
#else
    struct pollfd *pollfds;
    int            pollfds_capacity;
#endif
    fd_entry_t           *fd_head;
    fd_entry_t           *fd_tail;
    cobalt_timing_wheel_t wheel;
    timer_table_t         timer_table;
    int                   timer_count;
    uint64_t              next_timer_id;
    int                   running;
    int                   stop_flag;
    /* Cross-thread task dispatch and async wakeup */
    cobalt_lfqueue_t *post_queue;
    int               wakeup_fd;
#ifndef __linux__
    int wakeup_write_fd;
#endif
    fd_entry_t   wakeup_entry;
    _Atomic bool is_sleeping;
    /* Close callback */
    fd_handler_t        close_callback;
    void               *close_user_data;
    cobalt_allocator_t *alloc;
};

static inline void get_time_now(struct timespec *ts)
{
    clock_gettime(CLOCK_MONOTONIC, ts);
}

void cobalt_eventloop_drain_signals(cobalt_eventloop_t *loop);
void cobalt_eventloop_wheel_advance(cobalt_eventloop_t *loop, uint64_t target_time_ms);
void cobalt_eventloop_timers_destroy(cobalt_eventloop_t *loop);
#ifndef _WIN32
int cobalt_eventloop_calculate_timeout_ms(const cobalt_eventloop_t *loop,
                                          const struct timespec    *now);
#endif
int  cobalt_eventloop_platform_add_fd(cobalt_eventloop_t *loop, int fd, short events);
int  cobalt_eventloop_platform_mod_fd(cobalt_eventloop_t *loop,
                                      int                 fd,
                                      short               old_events,
                                      short               new_events);
int  cobalt_eventloop_platform_del_fd(cobalt_eventloop_t *loop, int fd);
void cobalt_eventloop_platform_wait(cobalt_eventloop_t *loop,
                                    int                *event_count_out,
                                    void              **entries_out,
                                    int                 max_events);

#endif /* COBALT_MODULE_EVENTLOOP_INTERNAL_H */
