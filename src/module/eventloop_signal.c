/**
 * @file eventloop_signal.c
 * @brief Signal handler table and deferred ring-buffer dispatch for the event loop
 */

#define _POSIX_C_SOURCE 200112L
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "eventloop_internal.h"

/* Signal ring buffer — async-signal-safe, fixed size */
static int                   g_signal_ring[COBALT_SIGNAL_RING_SIZE];
static volatile sig_atomic_t g_signal_head  = 0;
static volatile sig_atomic_t g_signal_tail  = 0;
static volatile sig_atomic_t g_signal_count = 0;

static signal_handler_entry_t g_signal_table[COBALT_MAX_SIGNAL_HANDLERS];

/* -------------------------------------------------------------------------- */
/**
 * @brief Record a caught signal into the ring buffer for deferred dispatch.
 *
 * @param signum Signal number caught by the OS handler.
 *
 * @note Async-signal-safe: only touches sig_atomic_t state, never calls back directly.
 */
#ifndef _WIN32
static void cobalt_signal_handler(int signum)
{
    /* Ring-buffer write is async-signal-safe (no malloc, no stdio) */
    int next = (g_signal_tail + 1) % COBALT_SIGNAL_RING_SIZE;
    if (next != (int)g_signal_head) {
        g_signal_ring[(int)g_signal_tail] = signum;
        g_signal_tail                     = (sig_atomic_t)next;
        g_signal_count++;
    }
}
#endif

/**
 * @brief Dispatch all signals pending in the ring buffer to registered handlers.
 *
 * @param loop Unused; signal state is process-global.
 */
void cobalt_eventloop_drain_signals(cobalt_eventloop_t *loop)
{
    (void)loop;
    while (g_signal_count > 0) {
        int signum    = g_signal_ring[(int)g_signal_head];
        g_signal_head = (sig_atomic_t)((g_signal_head + 1) % COBALT_SIGNAL_RING_SIZE);
        g_signal_count--;

        for (int i = 0; i < COBALT_MAX_SIGNAL_HANDLERS; i++) {
            if (g_signal_table[i].active && g_signal_table[i].signum == signum) {
                g_signal_table[i].callback((cobalt_fd_t)signum, 0, g_signal_table[i].user_data);
                break;
            }
        }
    }
}

/**
 * @brief Register a handler invoked when the process receives a signal.
 *
 * @param loop Unused; signal state is process-global.
 * @param signum Signal number to watch.
 * @param callback Handler invoked with the signal number on delivery.
 * @param user_data Opaque value passed to the handler.
 * @return 0 on success, -1 on invalid arguments, duplicates or a full table.
 */
int cobalt_eventloop_add_signal(cobalt_eventloop_t *loop,
                                int                 signum,
                                fd_handler_t        callback,
                                void               *user_data)
{
    (void)loop;
    if (signum <= 0 || !callback) {
        return -1;
    }
    /* Check for duplicate */
    for (int i = 0; i < COBALT_MAX_SIGNAL_HANDLERS; i++) {
        if (g_signal_table[i].active && g_signal_table[i].signum == signum) {
            return -1;
        }
    }
    /* Find free slot */
    int slot = -1;
    for (int i = 0; i < COBALT_MAX_SIGNAL_HANDLERS; i++) {
        if (!g_signal_table[i].active) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        return -1;
    }
    g_signal_table[slot].signum    = signum;
    g_signal_table[slot].callback  = callback;
    g_signal_table[slot].user_data = user_data;

#ifndef _WIN32
    g_signal_table[slot].active = 1;
    struct sigaction sa         = {};
    sa.sa_handler               = cobalt_signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(signum, &sa, NULL) != 0) {
        g_signal_table[slot].active = 0;
        return -1;
    }
#else
    (void)signum;
    (void)callback;
    (void)user_data;
    g_signal_table[slot].active = 0;
    return -1;
#endif
    return 0;
}
