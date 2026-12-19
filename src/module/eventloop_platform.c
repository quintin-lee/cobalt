/**
 * @file eventloop_platform.c
 * @brief Platform-specific fd management and UNIX socket helpers for the event loop
 */

#define _POSIX_C_SOURCE 200112L
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "eventloop_internal.h"

/* -------------------------------------------------------------------------- */
/* Platform-specific FD management                                            */
/* -------------------------------------------------------------------------- */
/**
 * @brief Register a file descriptor with the platform wait backend.
 *
 * @param loop Event loop owning the backend state.
 * @param fd Descriptor to watch.
 * @param events Event mask to wait for.
 * @return 0 on success, nonzero when the backend rejects the descriptor.
 */
int cobalt_eventloop_platform_add_fd(cobalt_eventloop_t *loop, int fd, short events)
{
#ifdef __linux__
    struct epoll_event ev = {0};
    ev.events             = events;
    ev.data.ptr           = NULL;
    return epoll_ctl(loop->epoll_fd, EPOLL_CTL_ADD, fd, &ev);
#elif __APPLE__
    (void)events;
    struct kevent kev;
    EV_SET(&kev, fd, EVFILT_READ, EV_ADD, 0, 0, NULL);
    return kevent(loop->kq, &kev, 1, NULL, 0, NULL);
#elif defined(_WIN32)
    (void)loop;
    (void)fd;
    (void)events;
    return -1;
#else
    int idx = fd;
    if (idx >= loop->pollfds_capacity) {
        int max_cap = (int)(INT_MAX / sizeof(struct pollfd));
        int new_cap;
        if (loop->pollfds_capacity == 0) {
            new_cap = COBALT_EVENTLOOP_DEFAULT_CAPACITY;
        } else if (loop->pollfds_capacity > max_cap / 2) {
            new_cap = max_cap; /* capped: retry same size; OOM -> -1 */
        } else {
            new_cap = loop->pollfds_capacity * 2;
        }
        struct pollfd *new_pfds = (struct pollfd *)loop->alloc->realloc(
            loop->alloc, loop->pollfds, sizeof(struct pollfd) * new_cap);
        if (!new_pfds) {
            return -1;
        }
        memset(new_pfds + loop->pollfds_capacity,
               0,
               sizeof(struct pollfd) * (new_cap - loop->pollfds_capacity));
        loop->pollfds          = new_pfds;
        loop->pollfds_capacity = new_cap;
    }
    loop->pollfds[idx].fd     = fd;
    loop->pollfds[idx].events = events;
    return 0;
#endif
}

/**
 * @brief Remove a descriptor from the platform wait backend.
 *
 * @param loop Event loop owning the backend state.
 * @param fd Descriptor to stop watching.
 * @return 0 on success, nonzero when the backend rejects the removal.
 */
int cobalt_eventloop_platform_del_fd(cobalt_eventloop_t *loop, int fd)
{
#ifdef __linux__
    return epoll_ctl(loop->epoll_fd, EPOLL_CTL_DEL, fd, NULL);
#elif __APPLE__
    struct kevent kev;
    EV_SET(&kev, fd, EVFILT_READ, EV_DELETE, 0, 0, NULL);
    return kevent(loop->kq, &kev, 1, NULL, 0, NULL);
#elif defined(_WIN32)
    (void)loop;
    (void)fd;
    return 0;
#else
    if (fd < 0 || fd >= loop->pollfds_capacity) {
        return 0;
    }
    loop->pollfds[fd].fd     = -1;
    loop->pollfds[fd].events = 0;
    return 0;
#endif
}

/**
 * @brief Block until backend events arrive or the timer timeout elapses.
 *
 * @param loop Event loop owning the backend state.
 * @param event_count_out Receives the number of ready events.
 * @param entries_out Receives the backend event array.
 * @param max_events Capacity of the caller event buffer (poll backend only).
 */
void cobalt_eventloop_platform_wait(cobalt_eventloop_t *loop,
                                    int                *event_count_out,
                                    void              **entries_out,
                                    int                 max_events)
{
    (void)max_events;
#ifdef __linux__
    int timeout_ms = cobalt_eventloop_calculate_timeout_ms(loop, NULL);
    *event_count_out =
        epoll_wait(loop->epoll_fd, loop->epoll_events, loop->epoll_capacity, timeout_ms);
    *entries_out = loop->epoll_events;
#elif __APPLE__
    int             timeout_ms = cobalt_eventloop_calculate_timeout_ms(loop, NULL);
    struct timespec ts         = {timeout_ms / 1000, (timeout_ms % 1000) * COBALT_NANOS_PER_MILLI};
    struct kevent   events[COBALT_EVENTLOOP_DEFAULT_CAPACITY];
    *event_count_out = kevent(loop->kq, NULL, 0, events, COBALT_EVENTLOOP_DEFAULT_CAPACITY, &ts);
    *entries_out     = events;
#elif defined(_WIN32)
    (void)loop;
    (void)max_events;
    *event_count_out = 0;
    *entries_out     = NULL;
#else
    int timeout_ms   = cobalt_eventloop_calculate_timeout_ms(loop, NULL);
    *event_count_out = poll(loop->pollfds, (nfds_t)loop->pollfds_capacity, timeout_ms);
    *entries_out     = loop->pollfds;
    (void)max_events;
#endif
}

/* -------------------------------------------------------------------------- */
/* UNIX domain socket helpers                                                 */
/* -------------------------------------------------------------------------- */

int cobalt_eventloop_create_unix_server(const char *path, cobalt_fd_t *sock_out)
{
#ifndef _WIN32
    if (!path || !sock_out) {
        return -1;
    }

    int sock = socket(AF_UNIX, SOCK_STREAM, 0);
    if (sock < 0) {
        return -1;
    }

    struct sockaddr_un addr = {};
    addr.sun_family         = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);

    /* Remove stale socket file */
    unlink(path);

    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(sock);
        return -1;
    }

    if (listen(sock, 128) < 0) {
        close(sock);
        unlink(path);
        return -1;
    }

    *sock_out = (cobalt_fd_t)sock;
    return 0;
#else
    (void)path;
    (void)sock_out;
    return -1;
#endif
}

int cobalt_eventloop_accept(cobalt_eventloop_t *loop,
                            cobalt_fd_t         listen_fd,
                            cobalt_events_t     events,
                            fd_handler_t        callback,
                            void               *user_data)
{
#ifndef _WIN32
    if (!loop || listen_fd < 0 || !callback) {
        return -1;
    }

    struct sockaddr_un client_addr = {};
    socklen_t          addrlen     = sizeof(client_addr);
    cobalt_fd_t        conn_fd = accept((int)listen_fd, (struct sockaddr *)&client_addr, &addrlen);
    if (conn_fd < 0) {
        return -1;
    }

    int ret = cobalt_eventloop_add_fd(loop, conn_fd, events, callback, user_data);
    if (ret < 0) {
        close(conn_fd);
    }
    return ret;
#else
    (void)loop;
    (void)listen_fd;
    (void)events;
    (void)callback;
    (void)user_data;
    return -1;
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
