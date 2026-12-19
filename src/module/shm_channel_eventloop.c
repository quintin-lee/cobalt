/**
 * @file shm_channel_eventloop.c
 * @brief EventLoop attachment and accessor API for shared memory channels
 */

#include "shm_channel_internal.h"
#include <stdlib.h>

#ifndef POLLIN
#define POLLIN 0x0001
#endif
#ifndef COBALT_EVENT_READ
#define COBALT_EVENT_READ POLLIN
#endif

cobalt_shm_mode_t cobalt_shm_channel_get_mode(const cobalt_shm_channel_t *chan)
{
    if (!chan) {
        return COBALT_SHM_MODE_UNKNOWN;
    }
    return chan->mode;
}

cobalt_shm_wait_policy_t cobalt_shm_channel_get_wait_policy(const cobalt_shm_channel_t *chan)
{
    if (!chan) {
        return COBALT_SHM_WAIT_SPIN;
    }
    return chan->wait_policy;
}

int cobalt_shm_channel_get_read_fd(const cobalt_shm_channel_t *chan)
{
    if (!chan || !chan->notif) {
        return -1;
    }
    return cobalt_notifier_get_fd(chan->notif);
}

static void shm_channel_eventloop_cb(cobalt_fd_t fd, cobalt_events_t events, void *user_data)
{
    (void)fd;
    (void)events;
    cobalt_shm_channel_t *chan = (cobalt_shm_channel_t *)user_data;
    if (!chan) {
        return;
    }

    /* Drain notifier descriptor */
    if (chan->notif) {
        cobalt_notifier_wait(chan->notif, 0);
    }

    if (!chan->cb) {
        return;
    }

    /* Batch drain all available messages */
    if (chan->mode == COBALT_SHM_MODE_SPSC && chan->spsc) {
        while (chan->attached_to_loop) {
            uint16_t    type    = 0;
            const void *payload = NULL;
            size_t      len     = 0;
            int         rc      = cobalt_shm_spsc_peek(chan->spsc, &type, &payload, &len);
            if (rc != COBALT_SUCCESS) {
                break;
            }
            chan->cb(chan, type, payload, len, chan->udata);
            if (!chan->attached_to_loop) {
                cobalt_shm_spsc_consume(chan->spsc);
                notify_writers_if_waiting(chan);
                break;
            }
            cobalt_shm_spsc_consume(chan->spsc);
            notify_writers_if_waiting(chan);
        }
    } else if (chan->mode == COBALT_SHM_MODE_MPMC && chan->mpmc) {
        if (chan->drain_buf && chan->drain_buf_size > 0) {
            while (chan->attached_to_loop) {
                size_t len = 0;
                int    rc =
                    cobalt_shm_mpmc_pop(chan->mpmc, chan->drain_buf, chan->drain_buf_size, &len);
                if (rc != COBALT_SUCCESS) {
                    break;
                }
                chan->cb(chan, 0, chan->drain_buf, len, chan->udata);
                notify_writers_if_waiting(chan);
            }
        }
    }
}

int cobalt_shm_channel_attach_eventloop(cobalt_shm_channel_t *chan,
                                        cobalt_eventloop_t   *loop,
                                        cobalt_shm_msg_cb     cb,
                                        void                 *user_data)
{
    if (!chan || !loop || !cb) {
        return COBALT_ERROR_INVALID_ARGUMENT;
    }
    if (chan->attached_to_loop) {
        return COBALT_ERROR_ALREADY_EXISTS;
    }
    int fd = cobalt_shm_channel_get_read_fd(chan);
    if (fd < 0) {
        return COBALT_ERROR_GENERAL;
    }

    if (chan->mode == COBALT_SHM_MODE_MPMC) {
        size_t slot_sz = cobalt_shm_mpmc_slot_size(chan->mpmc);
        if (slot_sz == 0) {
            slot_sz = 4096;
        }
        chan->drain_buf = malloc(slot_sz);
        if (!chan->drain_buf) {
            return COBALT_ERROR_OUT_OF_MEMORY;
        }
        chan->drain_buf_size = slot_sz;
    }

    chan->loop             = loop;
    chan->cb               = cb;
    chan->udata            = user_data;
    chan->attached_to_loop = true;

    /* Increment waiting_readers while managed by EventLoop so peer always notifies on write */
    if (chan->hdr) {
        atomic_fetch_add_explicit(&chan->hdr->waiting_readers, 1, memory_order_seq_cst);
    }

    int rc = cobalt_eventloop_add_fd(loop, fd, COBALT_EVENT_READ, shm_channel_eventloop_cb, chan);
    if (rc != 0) {
        if (chan->hdr) {
            atomic_fetch_sub_explicit(&chan->hdr->waiting_readers, 1, memory_order_seq_cst);
        }
        chan->loop             = NULL;
        chan->cb               = NULL;
        chan->udata            = NULL;
        chan->attached_to_loop = false;
        if (chan->drain_buf) {
            free(chan->drain_buf);
            chan->drain_buf      = NULL;
            chan->drain_buf_size = 0;
        }
        return COBALT_ERROR_GENERAL;
    }

    /* If messages are already present, notify to trigger initial read */
    if (chan->notif) {
        if (chan->mode == COBALT_SHM_MODE_SPSC && chan->spsc) {
            uint16_t    t;
            const void *p;
            size_t      l;
            if (cobalt_shm_spsc_peek(chan->spsc, &t, &p, &l) == COBALT_SUCCESS) {
                cobalt_notifier_notify(chan->notif);
            }
        } else if (chan->mode == COBALT_SHM_MODE_MPMC && chan->mpmc && chan->hdr) {
            uint64_t w = atomic_load_explicit(&chan->hdr->write_cursor, memory_order_relaxed);
            uint64_t r = atomic_load_explicit(&chan->hdr->read_cursor, memory_order_relaxed);
            if (w != r) {
                cobalt_notifier_notify(chan->notif);
            }
        }
    }

    return COBALT_SUCCESS;
}

int cobalt_shm_channel_detach_eventloop(cobalt_shm_channel_t *chan)
{
    if (!chan) {
        return COBALT_ERROR_INVALID_ARGUMENT;
    }
    if (!chan->attached_to_loop) {
        return COBALT_SUCCESS;
    }
    int fd = cobalt_shm_channel_get_read_fd(chan);
    if (fd >= 0 && chan->loop) {
        cobalt_eventloop_del_fd(chan->loop, fd);
    }
    if (chan->hdr) {
        atomic_fetch_sub_explicit(&chan->hdr->waiting_readers, 1, memory_order_seq_cst);
    }
    chan->loop             = NULL;
    chan->cb               = NULL;
    chan->udata            = NULL;
    chan->attached_to_loop = false;
    if (chan->drain_buf) {
        free(chan->drain_buf);
        chan->drain_buf      = NULL;
        chan->drain_buf_size = 0;
    }
    return COBALT_SUCCESS;
}
