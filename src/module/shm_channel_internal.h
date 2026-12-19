/**
 * @file shm_channel_internal.h
 * @brief Private channel state and wait-notification helpers for shm_channel
 */

#ifndef COBALT_MODULE_SHM_CHANNEL_INTERNAL_H
#define COBALT_MODULE_SHM_CHANNEL_INTERNAL_H

#include "cobalt/container/shm_ring.h"
#include "cobalt/module/eventloop.h"
#include "cobalt/module/shm_channel.h"
#include "cobalt/platform/notifier.h"
#include "cobalt/platform/shm.h"
#include "cobalt/platform/thread.h"
#include "cobalt/runtime/error.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ALIGN_UP(x, a) (((x) + (a) - 1) & ~((a) - 1))

struct cobalt_shm_channel {
    char                    *name;
    bool                     is_creator;
    cobalt_shm_mode_t        mode;
    cobalt_shm_wait_policy_t wait_policy;
    uint32_t                 spin_threshold;

    cobalt_shm_t        *shm;
    cobalt_notifier_t   *notif;
    cobalt_shm_spsc_t   *spsc;
    cobalt_shm_mpmc_t   *mpmc;
    cobalt_shm_header_t *hdr;

    cobalt_eventloop_t *loop;
    cobalt_shm_msg_cb   cb;
    void               *udata;
    bool                attached_to_loop;

    void  *drain_buf;
    size_t drain_buf_size;
};

static inline void notify_readers_if_waiting(cobalt_shm_channel_t *chan)
{
    if (chan->notif != NULL && chan->hdr != NULL) {
        if (atomic_load_explicit(&chan->hdr->waiting_readers, memory_order_seq_cst) > 0) {
            cobalt_notifier_notify(chan->notif);
        }
    }
}

static inline void notify_writers_if_waiting(cobalt_shm_channel_t *chan)
{
    if (chan->notif != NULL && chan->hdr != NULL) {
        if (atomic_load_explicit(&chan->hdr->waiting_writers, memory_order_seq_cst) > 0) {
            cobalt_notifier_notify(chan->notif);
        }
    }
}

#endif /* COBALT_MODULE_SHM_CHANNEL_INTERNAL_H */
