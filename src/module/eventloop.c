/**
 * @file eventloop.c
 * @brief Implementation of the event-driven I/O loop module
 */

#define _POSIX_C_SOURCE 200112L
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "eventloop_internal.h"

/* -------------------------------------------------------------------------- */
/* Cross-Thread Task Dispatch & Wakeup Helpers                                */
/* -------------------------------------------------------------------------- */
#ifndef _WIN32
/**
 * @brief Drain any bytes pending in the wakeup file descriptor.
 */
static void drain_wakeup_fd(cobalt_eventloop_t *loop)
{
#if defined(__linux__)
    if (loop->wakeup_fd >= 0) {
        uint64_t val;
        while (read(loop->wakeup_fd, &val, sizeof(val)) > 0) {
        }
    }
#else
    if (loop->wakeup_fd >= 0) {
        char buf[128];
        while (read(loop->wakeup_fd, buf, sizeof(buf)) > 0) {
        }
    }
#endif
}
#endif

/**
 * @brief Dequeue and execute all tasks posted to the loop's lock-free queue.
 */
static void drain_post_queue(cobalt_eventloop_t *loop)
{
    if (!loop->post_queue) {
        return;
    }
    void *item = NULL;
    while (cobalt_lfqueue_dequeue(loop->post_queue, &item) == 0 && item != NULL) {
        cobalt_post_task_t *task = (cobalt_post_task_t *)item;
        if (task->fn) {
            task->fn(task->arg);
        }
        loop->alloc->free(loop->alloc, task);
    }
}

/**
 * @brief Look up a registered descriptor entry by descriptor number.
 */
static fd_entry_t *find_fd_entry(cobalt_eventloop_t *loop, int fd)
{
    for (fd_entry_t *entry = loop->fd_head; entry; entry = entry->next) {
        if (entry->fd == fd) {
            return entry;
        }
    }
    return NULL;
}

/**
 * @brief Tear down partially initialized event loop resources after create failure.
 */
static void eventloop_cleanup_partial(cobalt_eventloop_t *loop)
{
    cobalt_allocator_t *alloc = loop->alloc;

    if (loop->post_queue) {
        cobalt_lfqueue_destroy(loop->post_queue);
        loop->post_queue = NULL;
    }
#ifndef _WIN32
    if (loop->wakeup_fd >= 0) {
        close(loop->wakeup_fd);
        loop->wakeup_fd = -1;
    }
#if !defined(__linux__)
    if (loop->wakeup_write_fd >= 0) {
        close(loop->wakeup_write_fd);
        loop->wakeup_write_fd = -1;
    }
#endif
#endif
#if defined(__linux__)
    if (loop->epoll_fd >= 0) {
        close(loop->epoll_fd);
        loop->epoll_fd = -1;
    }
    if (loop->epoll_events) {
        alloc->free(alloc, loop->epoll_events);
    }
#elif defined(__APPLE__)
    if (loop->kq >= 0) {
        close(loop->kq);
        loop->kq = -1;
    }
    if (loop->kqueue_events) {
        alloc->free(alloc, loop->kqueue_events);
    }
#elif !defined(_WIN32)
    if (loop->pollfds) {
        alloc->free(alloc, loop->pollfds);
    }
#endif
    alloc->free(alloc, loop);
}

#ifndef _WIN32
/**
 * @brief Wakeup handler invoked when wakeup_fd becomes readable.
 */
static void on_wakeup_event(cobalt_fd_t fd, cobalt_events_t events, void *user_data)
{
    (void)fd;
    (void)events;
    cobalt_eventloop_t *loop = (cobalt_eventloop_t *)user_data;
    drain_wakeup_fd(loop);
    drain_post_queue(loop);
}
#endif

/**
 * @brief Signal the kernel wakeup descriptor to unblock platform_wait.
 */
static void wakeup_loop(cobalt_eventloop_t *loop)
{
#if defined(__linux__)
    if (loop->wakeup_fd >= 0) {
        uint64_t one = 1;
        ssize_t  n   = write(loop->wakeup_fd, &one, sizeof(one));
        (void)n;
    }
#elif !defined(_WIN32)
    if (loop->wakeup_write_fd >= 0) {
        char    b = 1;
        ssize_t n = write(loop->wakeup_write_fd, &b, 1);
        (void)n;
    }
#else
    (void)loop;
#endif
}

/* -------------------------------------------------------------------------- */
/* Public API                                                                 */
/* -------------------------------------------------------------------------- */
/**
 * @brief Allocate and initialize an event loop with an explicit allocator.
 *
 * @param alloc Allocator used for the loop and all its state.
 * @return New event loop, or NULL when allocation or backend setup fails.
 */
static cobalt_eventloop_t *cobalt_eventloop_create_with_alloc(cobalt_allocator_t *alloc)
{
    cobalt_eventloop_t *loop =
        (cobalt_eventloop_t *)alloc->alloc(alloc, sizeof(cobalt_eventloop_t));
    if (!loop) {
        return NULL;
    }
    memset(loop, 0, sizeof(cobalt_eventloop_t));
    loop->alloc     = alloc;
    loop->wakeup_fd = -1;
#ifndef __linux__
    loop->wakeup_write_fd = -1;
#endif
#if defined(__linux__)
    loop->epoll_fd = -1;
#elif defined(__APPLE__)
    loop->kq = -1;
#endif

#if defined(__linux__)
    loop->epoll_fd = epoll_create1(0);
    if (loop->epoll_fd < 0) {
        alloc->free(alloc, loop);
        return NULL;
    }
    loop->epoll_capacity = COBALT_EVENTLOOP_DEFAULT_CAPACITY;
    loop->epoll_events   = (struct epoll_event *)alloc->alloc(
        alloc, sizeof(struct epoll_event) * (size_t)loop->epoll_capacity);
    if (!loop->epoll_events) {
        close(loop->epoll_fd);
        alloc->free(alloc, loop);
        return NULL;
    }
#elif defined(__APPLE__)
    loop->kq = kqueue();
    if (loop->kq < 0) {
        alloc->free(alloc, loop);
        return NULL;
    }
    loop->kqueue_capacity = COBALT_EVENTLOOP_DEFAULT_CAPACITY;
    loop->kqueue_events =
        (struct kevent *)alloc->alloc(alloc, sizeof(struct kevent) * (size_t)loop->kqueue_capacity);
    if (!loop->kqueue_events) {
        close(loop->kq);
        alloc->free(alloc, loop);
        return NULL;
    }
#endif

    memset(&loop->wheel, 0, sizeof(loop->wheel));
    struct timespec now;
    get_time_now(&now);
    loop->wheel.wheel_time_ms = (uint64_t)now.tv_sec * 1000ULL + (uint64_t)now.tv_nsec / 1000000ULL;
    if (loop->wheel.wheel_time_ms > 0) {
        loop->wheel.wheel_time_ms--;
    }
    memset(&loop->timer_table, 0, sizeof(loop->timer_table));
    loop->timer_count = 0;

    loop->post_queue =
        cobalt_lfqueue_create_with_allocator(COBALT_EVENTLOOP_DEFAULT_POST_CAPACITY, alloc);
    if (!loop->post_queue) {
        eventloop_cleanup_partial(loop);
        return NULL;
    }
    atomic_init(&loop->is_sleeping, false);

    loop->wakeup_entry.fd     = -1;
    loop->wakeup_entry.events = POLLIN;
#ifndef _WIN32
    loop->wakeup_entry.callback = on_wakeup_event;
#endif
    loop->wakeup_entry.user_data = loop;

#if defined(__linux__)
    loop->wakeup_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (loop->wakeup_fd < 0) {
        eventloop_cleanup_partial(loop);
        return NULL;
    }
    loop->wakeup_entry.fd = loop->wakeup_fd;
    if (cobalt_eventloop_platform_add_fd(loop, loop->wakeup_fd, POLLIN) != 0) {
        eventloop_cleanup_partial(loop);
        return NULL;
    }
#elif !defined(_WIN32)
    int pfd[2];
    if (pipe(pfd) != 0) {
        eventloop_cleanup_partial(loop);
        return NULL;
    }
    int flags0 = fcntl(pfd[0], F_GETFL, 0);
    if (flags0 < 0 || fcntl(pfd[0], F_SETFL, flags0 | O_NONBLOCK) < 0) {
        close(pfd[0]);
        close(pfd[1]);
        eventloop_cleanup_partial(loop);
        return NULL;
    }
    int flags1 = fcntl(pfd[1], F_GETFL, 0);
    if (flags1 < 0 || fcntl(pfd[1], F_SETFL, flags1 | O_NONBLOCK) < 0) {
        close(pfd[0]);
        close(pfd[1]);
        eventloop_cleanup_partial(loop);
        return NULL;
    }
    loop->wakeup_fd       = pfd[0];
    loop->wakeup_write_fd = pfd[1];
    loop->wakeup_entry.fd = loop->wakeup_fd;
    if (cobalt_eventloop_platform_add_fd(loop, loop->wakeup_fd, POLLIN) != 0) {
        eventloop_cleanup_partial(loop);
        return NULL;
    }
#else
    /* Windows has no fd backend; post() latency is bounded by the wait timeout. */
#endif

    return loop;
}

/**
 * @brief Create an event loop using the system allocator.
 *
 * @return New event loop, or NULL on failure.
 */
cobalt_eventloop_t *cobalt_eventloop_create(void)
{
    return cobalt_eventloop_create_with_alloc(cobalt_allocator_get_system());
}

/**
 * @brief Create an event loop using a caller-supplied allocator.
 *
 * @param alloc Allocator used for the loop and all its state.
 * @return New event loop, or NULL on NULL allocator or setup failure.
 */
cobalt_eventloop_t *cobalt_eventloop_create_with_allocator(cobalt_allocator_t *alloc)
{
    if (!alloc) {
        return NULL;
    }
    return cobalt_eventloop_create_with_alloc(alloc);
}

/**
 * @brief Release an event loop and all its descriptors, timers and state.
 *
 * @param loop Loop to destroy; NULL is ignored.
 *
 * @note Invokes the registered close callback before freeing the loop itself.
 */
void cobalt_eventloop_destroy(cobalt_eventloop_t *loop)
{
    if (!loop) {
        return;
    }

    /* Drain and free remaining posted tasks before releasing the queue */
    if (loop->post_queue) {
        void *item = NULL;
        while (cobalt_lfqueue_dequeue(loop->post_queue, &item) == 0 && item != NULL) {
            loop->alloc->free(loop->alloc, item);
        }
        cobalt_lfqueue_destroy(loop->post_queue);
        loop->post_queue = NULL;
    }

    /* Remove and close wakeup descriptors while the backend is still live */
#if defined(__linux__)
    if (loop->wakeup_fd >= 0) {
        (void)cobalt_eventloop_platform_del_fd(loop, loop->wakeup_fd);
        close(loop->wakeup_fd);
        loop->wakeup_fd = -1;
    }
#elif !defined(_WIN32)
    if (loop->wakeup_fd >= 0) {
        (void)cobalt_eventloop_platform_del_fd(loop, loop->wakeup_fd);
        close(loop->wakeup_fd);
        loop->wakeup_fd = -1;
    }
    if (loop->wakeup_write_fd >= 0) {
        close(loop->wakeup_write_fd);
        loop->wakeup_write_fd = -1;
    }
#endif

    /* Remove registered descriptors before tearing down the backend */
    for (fd_entry_t *fd = loop->fd_head; fd; fd = fd->next) {
        (void)cobalt_eventloop_platform_del_fd(loop, fd->fd);
    }
    fd_entry_t *fd = loop->fd_head;
    while (fd) {
        fd_entry_t *next = fd->next;
        loop->alloc->free(loop->alloc, fd);
        fd = next;
    }
    loop->fd_head = NULL;
    loop->fd_tail = NULL;

    cobalt_eventloop_timers_destroy(loop);

#if defined(__linux__)
    if (loop->epoll_fd >= 0) {
        close(loop->epoll_fd);
        loop->epoll_fd = -1;
    }
    if (loop->epoll_events) {
        loop->alloc->free(loop->alloc, loop->epoll_events);
        loop->epoll_events = NULL;
    }
#elif defined(__APPLE__)
    if (loop->kq >= 0) {
        close(loop->kq);
        loop->kq = -1;
    }
    if (loop->kqueue_events) {
        loop->alloc->free(loop->alloc, loop->kqueue_events);
        loop->kqueue_events = NULL;
    }
#elif !defined(_WIN32)
    if (loop->pollfds) {
        loop->alloc->free(loop->alloc, loop->pollfds);
        loop->pollfds = NULL;
    }
#endif

    if (loop->close_callback) {
        loop->close_callback(-1, 0, loop->close_user_data);
    }

    loop->alloc->free(loop->alloc, loop);
}

/**
 * @brief Set the callback invoked when the loop is destroyed.
 *
 * @param loop Event loop storing the callback.
 * @param callback Handler invoked at destroy time; may be NULL to clear.
 * @param user_data Opaque value passed to the handler.
 * @return 0 on success, -1 on NULL loop.
 */
int cobalt_eventloop_add_close_callback(cobalt_eventloop_t *loop,
                                        fd_handler_t        callback,
                                        void               *user_data)
{
    if (!loop) {
        return -1;
    }
    loop->close_callback  = callback;
    loop->close_user_data = user_data;
    return 0;
}

/**
 * @brief Watch a file descriptor and invoke a handler on activity.
 *
 * @param loop Event loop receiving the descriptor.
 * @param fd Descriptor to watch.
 * @param events Event mask to wait for.
 * @param callback Handler invoked on descriptor activity.
 * @param user_data Opaque value passed to the handler.
 * @return 0 on success, -1 on invalid arguments or backend failure.
 */
int cobalt_eventloop_add_fd(cobalt_eventloop_t *loop,
                            cobalt_fd_t         fd,
                            cobalt_events_t     events,
                            fd_handler_t        callback,
                            void               *user_data)
{
    if (!loop || fd < 0 || !callback) {
        return -1;
    }
    if (find_fd_entry(loop, (int)fd)) {
        return -1;
    }

    fd_entry_t *entry = (fd_entry_t *)loop->alloc->alloc(loop->alloc, sizeof(fd_entry_t));
    if (!entry) {
        return -1;
    }
    memset(entry, 0, sizeof(fd_entry_t));
    entry->fd        = (int)fd;
    entry->events    = (short)events;
    entry->callback  = callback;
    entry->user_data = user_data;

    if (cobalt_eventloop_platform_add_fd(loop, (int)fd, (short)events) < 0) {
        loop->alloc->free(loop->alloc, entry);
        return -1;
    }

    if (!loop->fd_head) {
        loop->fd_head = loop->fd_tail = entry;
    } else {
        loop->fd_tail->next = entry;
        loop->fd_tail       = entry;
    }
    return 0;
}

/**
 * @brief Replace the watch on a descriptor by re-adding it.
 *
 * @param loop Event loop owning the watch.
 * @param fd Descriptor to re-register.
 * @param events New event mask to wait for.
 * @param callback New handler invoked on descriptor activity.
 * @param user_data Opaque value passed to the handler.
 * @return 0 on success, -1 on invalid arguments or backend failure.
 */
int cobalt_eventloop_mod_fd(cobalt_eventloop_t *loop,
                            cobalt_fd_t         fd,
                            cobalt_events_t     events,
                            fd_handler_t        callback,
                            void               *user_data)
{
    if (!loop || fd < 0 || !callback) {
        return -1;
    }
    fd_entry_t *entry = find_fd_entry(loop, (int)fd);
    if (!entry) {
        return cobalt_eventloop_add_fd(loop, fd, events, callback, user_data);
    }
    if (cobalt_eventloop_platform_mod_fd(loop, (int)fd, entry->events, (short)events) != 0) {
        return -1;
    }
    entry->events    = (short)events;
    entry->callback  = callback;
    entry->user_data = user_data;
    return 0;
}

/**
 * @brief Stop watching a descriptor and release its loop state.
 *
 * @param loop Event loop owning the watch.
 * @param fd Descriptor to stop watching.
 * @return 0 on success, -1 when the descriptor is not watched.
 */
int cobalt_eventloop_del_fd(cobalt_eventloop_t *loop, cobalt_fd_t fd)
{
    if (!loop || fd < 0) {
        return -1;
    }

    fd_entry_t **prev = &loop->fd_head;
    fd_entry_t  *curr = *prev;
    fd_entry_t  *last = NULL;
    while (curr) {
        if (curr->fd == (int)fd) {
            if (cobalt_eventloop_platform_del_fd(loop, (int)fd) != 0) {
                return -1;
            }
            *prev = curr->next;
            if (loop->fd_tail == curr) {
                loop->fd_tail = last;
            }
            loop->alloc->free(loop->alloc, curr);
            return 0;
        }
        last = curr;
        prev = &curr->next;
        curr = curr->next;
    }
    return -1;
}

/**
 * @brief Run the loop until stop is requested.
 *
 * @param loop Event loop to run; NULL is ignored.
 */
void cobalt_eventloop_run(cobalt_eventloop_t *loop)
{
    if (!loop) {
        return;
    }
    loop->running   = 1;
    loop->stop_flag = 0;
    while (loop->running && !loop->stop_flag) {
        cobalt_eventloop_iteration(loop);
    }
    loop->running = 0;
}

/**
 * @brief Request a running loop to exit after the current iteration.
 *
 * @param loop Event loop to stop; NULL is ignored.
 *
 * @note Safe to call from within a loop callback.
 */
void cobalt_eventloop_stop(cobalt_eventloop_t *loop)
{
    if (loop) {
        loop->stop_flag = 1;
    }
}

/**
 * @brief Fire due timers, dispatch signals and wait for one backend event batch.
 *
 * @param loop Event loop to drive forward.
 * @return 0 on success, -1 on NULL loop.
 */
int cobalt_eventloop_iteration(cobalt_eventloop_t *loop)
{
    if (!loop) {
        return -1;
    }

    struct timespec now;
    get_time_now(&now);
    uint64_t now_ms = (uint64_t)now.tv_sec * 1000ULL + (uint64_t)now.tv_nsec / 1000000ULL;
    cobalt_eventloop_wheel_advance(loop, now_ms);
    cobalt_eventloop_drain_signals(loop);

    /* Drain any posted tasks before possibly sleeping */
    drain_post_queue(loop);

    /* Mark as sleeping before platform_wait */
    atomic_store_explicit(&loop->is_sleeping, true, memory_order_seq_cst);
    /* Re-check if tasks arrived right before setting is_sleeping */
    if (!cobalt_lfqueue_is_empty(loop->post_queue)) {
        atomic_store_explicit(&loop->is_sleeping, false, memory_order_relaxed);
        drain_post_queue(loop);
    }

    int   event_count = 0;
    void *entries     = NULL;
    cobalt_eventloop_platform_wait(loop, &event_count, &entries, 0);

    /* Loop thread has unblocked */
    atomic_store_explicit(&loop->is_sleeping, false, memory_order_relaxed);

#ifdef __linux__
    struct epoll_event *ev_events = (struct epoll_event *)entries;
    for (int i = 0; i < event_count; i++) {
        int fd = ev_events[i].data.fd;
        if (fd == loop->wakeup_fd) {
            on_wakeup_event(fd, 0, loop);
            continue;
        }
        fd_entry_t *entry = find_fd_entry(loop, fd);
        if (entry && entry->callback) {
            entry->callback(entry->fd, (cobalt_events_t)ev_events[i].events, entry->user_data);
        }
    }
#elif __APPLE__
    struct kevent *kqueue_entries = (struct kevent *)entries;
    for (int i = 0; i < event_count; i++) {
        int fd = (int)kqueue_entries[i].ident;
        if (fd == loop->wakeup_fd) {
            on_wakeup_event(fd, 0, loop);
            continue;
        }
        short revents = 0;
        if (kqueue_entries[i].filter == EVFILT_READ) {
            revents |= POLLIN;
        } else if (kqueue_entries[i].filter == EVFILT_WRITE) {
            revents |= POLLOUT;
        }
        if (kqueue_entries[i].flags & EV_ERROR) {
            revents |= POLLERR;
        }
        if ((kqueue_entries[i].flags & EV_EOF) && (revents & POLLOUT)) {
            revents |= POLLERR;
        }
        fd_entry_t *entry = find_fd_entry(loop, fd);
        if (entry && entry->callback) {
            entry->callback(entry->fd, revents, entry->user_data);
        }
    }
#elif defined(_WIN32)
    (void)event_count;
    (void)entries;
#else
    if (entries && event_count > 0) {
        struct pollfd *pfds = (struct pollfd *)entries;
        for (int i = 0; i < loop->pollfds_capacity; i++) {
            if (pfds[i].fd < 0 || pfds[i].revents == 0) {
                continue;
            }
            int   fd        = pfds[i].fd;
            short revents   = pfds[i].revents;
            pfds[i].revents = 0;
            if (fd == loop->wakeup_fd) {
                on_wakeup_event(fd, 0, loop);
                continue;
            }
            fd_entry_t *entry = find_fd_entry(loop, fd);
            if (entry && entry->callback) {
                entry->callback(entry->fd, (cobalt_events_t)revents, entry->user_data);
            }
        }
    }
#endif

    /* Drain posted tasks after I/O callbacks */
    drain_post_queue(loop);

    get_time_now(&now);
    now_ms = (uint64_t)now.tv_sec * 1000ULL + (uint64_t)now.tv_nsec / 1000000ULL;
    cobalt_eventloop_wheel_advance(loop, now_ms);

    return 0;
}

/**
 * @brief Post an asynchronous task to be executed on the event loop thread
 *
 * @param loop Event loop object
 * @param fn Callback function to execute
 * @param arg User data passed to callback function
 * @return 0 on success, -1 on invalid arguments or queue failure
 */
int cobalt_eventloop_post(cobalt_eventloop_t *loop, cobalt_loop_task_fn_t fn, void *arg)
{
    if (!loop || !fn || !loop->post_queue) {
        return -1;
    }

    cobalt_post_task_t *task =
        (cobalt_post_task_t *)loop->alloc->alloc(loop->alloc, sizeof(cobalt_post_task_t));
    if (!task) {
        return -1;
    }
    task->fn  = fn;
    task->arg = arg;

    int ret = -1;
    for (int retry = 0; retry < 1000; retry++) {
        ret = cobalt_lfqueue_enqueue(loop->post_queue, task);
        if (ret == 0) {
            break;
        }
        cobalt_thread_yield();
    }
    if (ret != 0) {
        loop->alloc->free(loop->alloc, task);
        return -1;
    }

    /* Syscall coalescing: only issue kernel write if loop thread is sleeping */
    if (atomic_exchange_explicit(&loop->is_sleeping, false, memory_order_seq_cst)) {
        wakeup_loop(loop);
    }

    return 0;
}
