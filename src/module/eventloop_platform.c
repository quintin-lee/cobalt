/**
 * @file eventloop_platform.c
 * @brief Platform-specific fd management and UNIX socket helpers for the event loop
 */

#define _POSIX_C_SOURCE 200112L
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "eventloop_internal.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

/* -------------------------------------------------------------------------- */
/* Platform-specific FD management                                            */
/* -------------------------------------------------------------------------- */

#if defined(__APPLE__)
static int eventloop_kqueue_update(int kq, int fd, int16_t filter, uint16_t flags)
{
    struct kevent kev;
    EV_SET(&kev, (uintptr_t)fd, filter, flags, 0, 0, NULL);
    return kevent(kq, &kev, 1, NULL, 0, NULL);
}
#endif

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
    ev.data.fd            = fd;
    return epoll_ctl(loop->epoll_fd, EPOLL_CTL_ADD, fd, &ev);
#elif __APPLE__
    int want_read  = (events & POLLIN) != 0;
    int want_write = (events & POLLOUT) != 0;
    if (!want_read && !want_write) {
        return -1;
    }
    int added_read  = 0;
    int added_write = 0;
    if (want_read) {
        if (eventloop_kqueue_update(loop->kq, fd, EVFILT_READ, EV_ADD | EV_ENABLE) < 0) {
            return -1;
        }
        added_read = 1;
    }
    if (want_write) {
        if (eventloop_kqueue_update(loop->kq, fd, EVFILT_WRITE, EV_ADD | EV_ENABLE) < 0) {
            if (added_read) {
                (void)eventloop_kqueue_update(loop->kq, fd, EVFILT_READ, EV_DELETE);
            }
            return -1;
        }
        added_write = 1;
    }
    (void)added_write;
    return 0;
#elif defined(_WIN32)
    (void)loop;
    (void)fd;
    (void)events;
    return -1;
#else
    int idx = fd;
    if (idx < 0) {
        return -1;
    }
    if (idx >= loop->pollfds_capacity) {
        int max_cap = (int)(INT_MAX / sizeof(struct pollfd));
        if (idx >= max_cap) {
            return -1;
        }
        int new_cap;
        if (loop->pollfds_capacity == 0) {
            new_cap = COBALT_EVENTLOOP_DEFAULT_CAPACITY;
        } else if (loop->pollfds_capacity > max_cap / 2) {
            new_cap = max_cap;
        } else {
            new_cap = loop->pollfds_capacity * 2;
        }
        if (idx >= new_cap) {
            new_cap = idx + 1;
        }
        struct pollfd *new_pfds = (struct pollfd *)loop->alloc->realloc(
            loop->alloc, loop->pollfds, sizeof(struct pollfd) * (size_t)new_cap);
        if (!new_pfds) {
            return -1;
        }
        for (int i = loop->pollfds_capacity; i < new_cap; i++) {
            new_pfds[i].fd      = -1;
            new_pfds[i].events  = 0;
            new_pfds[i].revents = 0;
        }
        loop->pollfds          = new_pfds;
        loop->pollfds_capacity = new_cap;
    }
    loop->pollfds[idx].fd      = fd;
    loop->pollfds[idx].events  = events;
    loop->pollfds[idx].revents = 0;
    return 0;
#endif
}

/**
 * @brief Update an existing descriptor watch in the platform wait backend.
 *
 * @param loop Event loop owning the backend state.
 * @param fd Watched descriptor.
 * @param old_events Previously registered event mask.
 * @param new_events Replacement event mask.
 * @return 0 on success, nonzero on backend failure (original watch retained).
 */
int cobalt_eventloop_platform_mod_fd(cobalt_eventloop_t *loop,
                                     int                 fd,
                                     short               old_events,
                                     short               new_events)
{
#ifdef __linux__
    (void)old_events;
    struct epoll_event ev = {0};
    ev.events             = new_events;
    ev.data.fd            = fd;
    return epoll_ctl(loop->epoll_fd, EPOLL_CTL_MOD, fd, &ev);
#elif __APPLE__
    int old_read  = (old_events & POLLIN) != 0;
    int old_write = (old_events & POLLOUT) != 0;
    int new_read  = (new_events & POLLIN) != 0;
    int new_write = (new_events & POLLOUT) != 0;
    if (!new_read && !new_write) {
        return -1;
    }
    int added_read  = 0;
    int added_write = 0;
    if (new_read) {
        if (eventloop_kqueue_update(loop->kq, fd, EVFILT_READ, EV_ADD | EV_ENABLE) < 0) {
            return -1;
        }
        if (!old_read) {
            added_read = 1;
        }
    }
    if (new_write) {
        if (eventloop_kqueue_update(loop->kq, fd, EVFILT_WRITE, EV_ADD | EV_ENABLE) < 0) {
            if (added_read) {
                (void)eventloop_kqueue_update(loop->kq, fd, EVFILT_READ, EV_DELETE);
            }
            return -1;
        }
        if (!old_write) {
            added_write = 1;
        }
    }
    int failed = 0;
    if (old_read && !new_read) {
        if (eventloop_kqueue_update(loop->kq, fd, EVFILT_READ, EV_DELETE) < 0) {
            failed = 1;
        }
    }
    if (old_write && !new_write) {
        if (eventloop_kqueue_update(loop->kq, fd, EVFILT_WRITE, EV_DELETE) < 0) {
            failed = 1;
        }
    }
    if (failed) {
        if (added_read) {
            (void)eventloop_kqueue_update(loop->kq, fd, EVFILT_READ, EV_DELETE);
        }
        if (added_write) {
            (void)eventloop_kqueue_update(loop->kq, fd, EVFILT_WRITE, EV_DELETE);
        }
        return -1;
    }
    return 0;
#elif defined(_WIN32)
    (void)loop;
    (void)fd;
    (void)old_events;
    (void)new_events;
    return -1;
#else
    (void)old_events;
    if (fd < 0 || fd >= loop->pollfds_capacity || loop->pollfds[fd].fd != fd) {
        return -1;
    }
    loop->pollfds[fd].events  = new_events;
    loop->pollfds[fd].revents = 0;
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
    int rc_read  = eventloop_kqueue_update(loop->kq, fd, EVFILT_READ, EV_DELETE);
    int rc_write = eventloop_kqueue_update(loop->kq, fd, EVFILT_WRITE, EV_DELETE);
    return (rc_read == 0 || rc_write == 0) ? 0 : -1;
#elif defined(_WIN32)
    (void)loop;
    (void)fd;
    return -1;
#else
    if (fd < 0 || fd >= loop->pollfds_capacity) {
        return -1;
    }
    loop->pollfds[fd].fd      = -1;
    loop->pollfds[fd].events  = 0;
    loop->pollfds[fd].revents = 0;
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
    if (!loop || !event_count_out || !entries_out) {
        return;
    }
#ifdef __linux__
    int timeout_ms = cobalt_eventloop_calculate_timeout_ms(loop, NULL);
    int rc = epoll_wait(loop->epoll_fd, loop->epoll_events, loop->epoll_capacity, timeout_ms);
    if (rc < 0) {
        rc = 0;
    }
    *event_count_out = rc;
    *entries_out     = loop->epoll_events;
#elif __APPLE__
    int timeout_ms = cobalt_eventloop_calculate_timeout_ms(loop, NULL);
    if (timeout_ms < 0) {
        timeout_ms = 0;
    }
    struct timespec ts = {timeout_ms / 1000, (long)(timeout_ms % 1000) * COBALT_NANOS_PER_MILLI};
    int             rc = kevent(loop->kq, NULL, 0, loop->kqueue_events, loop->kqueue_capacity, &ts);
    if (rc < 0) {
        rc = 0;
    }
    *event_count_out = rc;
    *entries_out     = loop->kqueue_events;
#elif defined(_WIN32)
    int timeout_ms = cobalt_eventloop_calculate_timeout_ms(loop, NULL);
    if (timeout_ms < 0) {
        timeout_ms = 0;
    }
    Sleep((DWORD)timeout_ms);
    *event_count_out = 0;
    *entries_out     = NULL;
#else
    int timeout_ms = cobalt_eventloop_calculate_timeout_ms(loop, NULL);
    int rc         = poll(loop->pollfds, (nfds_t)loop->pollfds_capacity, timeout_ms);
    if (rc < 0) {
        rc = 0;
    }
    *event_count_out = rc;
    *entries_out     = loop->pollfds;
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
