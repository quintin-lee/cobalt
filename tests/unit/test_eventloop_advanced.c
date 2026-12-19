/**
 * @file test_eventloop_advanced.c
 * @brief Event loop timing-wheel, cross-thread post and stream stress tests.
 */

#include "cobalt/module/eventloop.h"
#include "cobalt/platform/thread.h"
#include "test_framework.h"
#include <stdatomic.h>
#include <stdbool.h>
#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#else
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#endif

#include <stdlib.h>
#include <string.h>

/* -------------------------------------------------------------------------- */
/* Timing Wheel Stress & Cascading Tests                                      */
/* -------------------------------------------------------------------------- */

typedef struct {
    uint64_t timer_id;
    int      fire_count;
    int      cancelled;
} tw_stress_item_t;

static void on_tw_stress_timer(uint64_t id, void *user_data)
{
    (void)id;
    tw_stress_item_t *item = (tw_stress_item_t *)user_data;
    if (item) {
        item->fire_count++;
    }
}

void test_eventloop_timing_wheel_stress(void)
{
    printf("Testing timing wheel stress (10,000 timers across 4 levels + 5,000 cancels)...\n");

    cobalt_eventloop_t *loop = cobalt_eventloop_create();
    TEST_ASSERT(loop != NULL);

    const int         total = 10000;
    tw_stress_item_t *items = (tw_stress_item_t *)malloc(sizeof(tw_stress_item_t) * (size_t)total);
    TEST_ASSERT(items != NULL);
    memset(items, 0, sizeof(tw_stress_item_t) * (size_t)total);

    /* 1. Add 10,000 timers spread across all 4 timing wheel levels */
    for (int i = 0; i < total; i++) {
        cobalt_timeout_ms_t delay;
        int                 bucket = i % 4;
        if (bucket == 0) {
            /* Level 0: 1 .. 250 ms */
            delay = (cobalt_timeout_ms_t)(1 + (i % 250));
        } else if (bucket == 1) {
            /* Level 1: 300 .. 15,000 ms */
            delay = (cobalt_timeout_ms_t)(300 + ((i * 7) % 14000));
        } else if (bucket == 2) {
            /* Level 2: 20,000 .. 500,000 ms */
            delay = (cobalt_timeout_ms_t)(20000 + ((i * 47) % 480000));
        } else {
            /* Level 3: 1,500,000 .. 50,000,000 ms */
            delay = (cobalt_timeout_ms_t)(1500000 + (((uint64_t)i * 4999ULL) % 48000000ULL));
        }

        items[i].timer_id =
            cobalt_eventloop_add_timer(loop, delay, 0, on_tw_stress_timer, &items[i]);
        TEST_ASSERT(items[i].timer_id != 0);
    }

    /* 2. Mid-flight cancellation: delete 5,000 timers (all even indices) */
    int cancelled_count = 0;
    for (int i = 0; i < total; i += 2) {
        int ret = cobalt_eventloop_del_timer(loop, items[i].timer_id);
        TEST_ASSERT(ret == 0);
        items[i].cancelled = 1;
        cancelled_count++;

        /* Verify double-deletion returns -1 */
        int ret2 = cobalt_eventloop_del_timer(loop, items[i].timer_id);
        TEST_ASSERT(ret2 == -1);
    }
    TEST_ASSERT(cancelled_count == 5000);

    /* 3. Run a short iteration */
    cobalt_eventloop_iteration(loop);

    /* Verify cancelled timers NEVER fired */
    for (int i = 0; i < total; i += 2) {
        TEST_ASSERT(items[i].fire_count == 0);
    }

    /* 4. Clean up remaining 5,000 timers via destroy */
    cobalt_eventloop_destroy(loop);
    free(items);

    printf("  Timing wheel stress test passed\n");
}

#ifndef _WIN32
typedef struct {
    uint64_t timer_id;
    int      fired;
    int      order;
} tw_cascade_ctx_t;

static int g_cascade_seq = 0;

static void on_tw_cascade_timer(uint64_t id, void *user_data)
{
    (void)id;
    tw_cascade_ctx_t *ctx = (tw_cascade_ctx_t *)user_data;
    if (ctx) {
        ctx->fired = 1;
        ctx->order = ++g_cascade_seq;
    }
}
#endif

void test_eventloop_timing_wheel_cascade(void)
{
#ifndef _WIN32
    printf("Testing timing wheel cascading across levels...\n");

    cobalt_eventloop_t *loop = cobalt_eventloop_create();
    TEST_ASSERT(loop != NULL);

    g_cascade_seq           = 0;
    tw_cascade_ctx_t ctx_l0 = {0};
    tw_cascade_ctx_t ctx_l1 = {0};
    tw_cascade_ctx_t ctx_l2 = {0};

    /* Timer 1: 5 ms (Level 0) */
    ctx_l0.timer_id = cobalt_eventloop_add_timer(loop, 5, 0, on_tw_cascade_timer, &ctx_l0);
    TEST_ASSERT(ctx_l0.timer_id != 0);

    /* Timer 2: 260 ms (Level 1, crosses 256 ms boundary and cascades to Level 0) */
    ctx_l1.timer_id = cobalt_eventloop_add_timer(loop, 260, 0, on_tw_cascade_timer, &ctx_l1);
    TEST_ASSERT(ctx_l1.timer_id != 0);

    /* Timer 3: 25,000 ms (Level 2, cancelled before cascade) */
    ctx_l2.timer_id = cobalt_eventloop_add_timer(loop, 25000, 0, on_tw_cascade_timer, &ctx_l2);
    TEST_ASSERT(ctx_l2.timer_id != 0);

    /* Cancel Level 2 timer */
    int ret = cobalt_eventloop_del_timer(loop, ctx_l2.timer_id);
    TEST_ASSERT(ret == 0);

    /* Fire Level 0 timer */
    usleep(10000); /* 10 ms */
    cobalt_eventloop_iteration(loop);
    TEST_ASSERT(ctx_l0.fired == 1);
    TEST_ASSERT(ctx_l1.fired == 0);

    /* Sleep until Level 1 timer fires (>260 ms total) */
    usleep(270000); /* 270 ms */
    cobalt_eventloop_iteration(loop);
    TEST_ASSERT(ctx_l1.fired == 1);
    TEST_ASSERT(ctx_l2.fired == 0);

    TEST_ASSERT(ctx_l0.order < ctx_l1.order);

    cobalt_eventloop_destroy(loop);
    printf("  Timing wheel cascade test passed\n");
#else
    printf("  Skipping cascade test on Windows\n");
#endif
}

#ifndef _WIN32
typedef struct {
    uint64_t            timer_id;
    int                 fire_count;
    cobalt_eventloop_t *loop;
} tw_repeat_ctx_t;

static void on_tw_repeating_timer(uint64_t id, void *user_data)
{
    tw_repeat_ctx_t *ctx = (tw_repeat_ctx_t *)user_data;
    if (ctx) {
        ctx->fire_count++;
        /* Delete self on 3rd firing */
        if (ctx->fire_count == 3) {
            int ret = cobalt_eventloop_del_timer(ctx->loop, id);
            TEST_ASSERT(ret == 0);
        }
    }
}
#endif

void test_eventloop_timing_wheel_repeating(void)
{
#ifndef _WIN32
    printf("Testing timing wheel repeating timer with in-callback deletion...\n");

    cobalt_eventloop_t *loop = cobalt_eventloop_create();
    TEST_ASSERT(loop != NULL);

    tw_repeat_ctx_t ctx = {0};
    ctx.loop            = loop;

    /* Add repeating timer: timeout 5ms, interval 5ms */
    ctx.timer_id = cobalt_eventloop_add_timer(loop, 5, 5, on_tw_repeating_timer, &ctx);
    TEST_ASSERT(ctx.timer_id != 0);

    /* Run several iterations with small sleeps */
    for (int i = 0; i < 10; i++) {
        usleep(6000); /* 6 ms */
        cobalt_eventloop_iteration(loop);
    }

    /* It should have fired exactly 3 times because it deleted itself on the 3rd firing */
    TEST_ASSERT(ctx.fire_count == 3);

    cobalt_eventloop_destroy(loop);
    printf("  Timing wheel repeating timer test passed\n");
#else
    printf("  Skipping repeating timer test on Windows\n");
#endif
}

#ifndef _WIN32
typedef struct {
    cobalt_eventloop_t *loop;
    int                 count;
    atomic_int         *target_counter;
} post_worker_arg_t;

static void post_task_cb(void *arg)
{
    atomic_int *counter = (atomic_int *)arg;
    atomic_fetch_add_explicit(counter, 1, memory_order_relaxed);
}

static void *post_worker_thread(void *arg)
{
    post_worker_arg_t *w = (post_worker_arg_t *)arg;
    for (int i = 0; i < w->count; i++) {
        while (cobalt_eventloop_post(w->loop, post_task_cb, w->target_counter) != 0) {
            cobalt_thread_yield();
        }
    }
    return NULL;
}
#endif

void test_eventloop_cross_thread_post(void)
{
#ifndef _WIN32
    printf("Testing eventloop cross-thread post and eventfd wakeup...\n");

    cobalt_eventloop_t *loop = cobalt_eventloop_create();
    TEST_ASSERT(loop != NULL);

    atomic_int counter;
    atomic_init(&counter, 0);

    const int         num_threads = 4;
    const int         per_thread  = 5000;
    const int         total_tasks = num_threads * per_thread;
    cobalt_thread_t   threads[4];
    post_worker_arg_t args[4];

    for (int i = 0; i < num_threads; i++) {
        args[i].loop           = loop;
        args[i].count          = per_thread;
        args[i].target_counter = &counter;
        int ret                = cobalt_thread_create(post_worker_thread, &args[i], &threads[i]);
        TEST_ASSERT(ret == 0);
    }

    while (atomic_load_explicit(&counter, memory_order_relaxed) < total_tasks) {
        cobalt_eventloop_iteration(loop);
    }

    for (int i = 0; i < num_threads; i++) {
        cobalt_thread_join(threads[i]);
    }

    TEST_ASSERT(atomic_load_explicit(&counter, memory_order_relaxed) == total_tasks);

    cobalt_eventloop_destroy(loop);
    printf("  Eventloop cross-thread post test passed\n");
#else
    printf("  Skipping cross-thread post test on Windows\n");
#endif
}

#ifndef _WIN32
typedef struct {
    size_t   total_sent;
    size_t   total_received;
    uint32_t send_crc;
    uint32_t recv_crc;
    bool     write_complete_fired;
} stream_echo_ctx_t;

static void
on_server_stream_read(cobalt_stream_t *stream, cobalt_buffer_t *read_buf, void *user_data)
{
    (void)user_data;
    /* Server echoes everything directly back using send_buffer */
    cobalt_stream_send_buffer(stream, read_buf);
}

static void
on_client_stream_read(cobalt_stream_t *stream, cobalt_buffer_t *read_buf, void *user_data)
{
    (void)stream;
    stream_echo_ctx_t *ctx      = (stream_echo_ctx_t *)user_data;
    size_t             readable = cobalt_buffer_readable_bytes(read_buf);
    if (readable > 0) {
        const char *data = cobalt_buffer_peek(read_buf);
        for (size_t i = 0; i < readable; i++) {
            ctx->recv_crc = ctx->recv_crc * 31 + (uint8_t)data[i];
        }
        ctx->total_received += readable;
        cobalt_buffer_retrieve_all(read_buf);
    }
}

static void on_client_stream_write_complete(cobalt_stream_t *stream, void *user_data)
{
    (void)stream;
    stream_echo_ctx_t *ctx    = (stream_echo_ctx_t *)user_data;
    ctx->write_complete_fired = true;
}
#endif

void test_eventloop_stream_echo(void)
{
#ifndef _WIN32
    printf("Testing cobalt_stream_t async buffered stream (10MB echo)...\n");

    cobalt_eventloop_t *loop = cobalt_eventloop_create();
    TEST_ASSERT(loop != NULL);

    int fds[2];
    int ret = socketpair(AF_UNIX, SOCK_STREAM, 0, fds);
    TEST_ASSERT(ret == 0);

    stream_echo_ctx_t ctx = {0};

    cobalt_stream_t *client = cobalt_stream_create(loop, fds[0], &ctx);
    cobalt_stream_t *server = cobalt_stream_create(loop, fds[1], NULL);
    TEST_ASSERT(client != NULL);
    TEST_ASSERT(server != NULL);

    TEST_ASSERT(cobalt_stream_get_input_buffer(client) != NULL);
    TEST_ASSERT(cobalt_stream_get_output_buffer(client) != NULL);

    cobalt_stream_set_callbacks(server, on_server_stream_read, NULL, NULL);
    cobalt_stream_set_callbacks(
        client, on_client_stream_read, on_client_stream_write_complete, NULL);

    /* Edge case check: NULL / zero length */
    TEST_ASSERT(cobalt_stream_send(client, "", 0) == 0);
    TEST_ASSERT(cobalt_stream_send(NULL, "a", 1) == -1);

    const size_t total_payload = 10 * 1024 * 1024; /* 10 MB */
    const size_t chunk_size    = 65536;            /* 64 KB */
    char        *chunk         = (char *)malloc(chunk_size);
    TEST_ASSERT(chunk != NULL);

    /* Stream 10MB across in bursts of 512KB to exercise partial write buffering and POLLOUT */
    size_t sent = 0;
    while (sent < total_payload || ctx.total_received < total_payload) {
        size_t burst = 0;
        while (sent < total_payload && burst < 512 * 1024) {
            size_t to_send = total_payload - sent;
            if (to_send > chunk_size) {
                to_send = chunk_size;
            }
            for (size_t i = 0; i < to_send; i++) {
                chunk[i]     = (char)((sent + i) & 0xFF);
                ctx.send_crc = ctx.send_crc * 31 + (uint8_t)chunk[i];
            }
            int sret = cobalt_stream_send(client, chunk, to_send);
            TEST_ASSERT(sret == 0);
            sent += to_send;
            burst += to_send;
            ctx.total_sent = sent;
        }

        cobalt_eventloop_iteration(loop);
    }

    free(chunk);

    TEST_ASSERT(ctx.total_sent == total_payload);
    TEST_ASSERT(ctx.total_received == total_payload);
    TEST_ASSERT(ctx.send_crc == ctx.recv_crc);
    TEST_ASSERT(ctx.write_complete_fired == true);

    cobalt_stream_destroy(client);
    cobalt_stream_destroy(server);
    close(fds[0]);
    close(fds[1]);

    cobalt_eventloop_destroy(loop);
    printf("  cobalt_stream_t 10MB echo test passed\n");
#else
    printf("  Skipping stream echo test on Windows\n");
#endif
}

/* -------------------------------------------------------------------------- */
/* Event loop OOM cleanup and descriptor registration regressions            */
/* -------------------------------------------------------------------------- */

typedef struct {
    cobalt_allocator_t base;
    int                alloc_calls;
    int                fail_at;
    void              *live[512];
    int                live_count;
} ev_fail_alloc_t;

static void ev_fail_track(ev_fail_alloc_t *ctx, void *ptr)
{
    if (ptr && ctx->live_count < 512) {
        ctx->live[ctx->live_count++] = ptr;
    }
}

static void ev_fail_untrack(ev_fail_alloc_t *ctx, void *ptr)
{
    for (int i = 0; i < ctx->live_count; i++) {
        if (ctx->live[i] == ptr) {
            ctx->live[i] = ctx->live[--ctx->live_count];
            return;
        }
    }
}

static void *ev_fail_alloc(cobalt_allocator_t *self, size_t size)
{
    ev_fail_alloc_t *ctx = (ev_fail_alloc_t *)self;
    ctx->alloc_calls++;
    if (ctx->fail_at > 0 && ctx->alloc_calls >= ctx->fail_at) {
        return NULL;
    }
    void *ptr = malloc(size);
    ev_fail_track(ctx, ptr);
    return ptr;
}

static void ev_fail_free(cobalt_allocator_t *self, void *ptr)
{
    ev_fail_alloc_t *ctx = (ev_fail_alloc_t *)self;
    ev_fail_untrack(ctx, ptr);
    free(ptr);
}

static void *ev_fail_realloc(cobalt_allocator_t *self, void *ptr, size_t size)
{
    ev_fail_alloc_t *ctx = (ev_fail_alloc_t *)self;
    ctx->alloc_calls++;
    if (ctx->fail_at > 0 && ctx->alloc_calls >= ctx->fail_at) {
        return NULL;
    }
    ev_fail_untrack(ctx, ptr);
    void *out = realloc(ptr, size);
    if (out) {
        ev_fail_track(ctx, out);
    } else if (ptr) {
        ev_fail_track(ctx, ptr);
    }
    return out;
}

static void ev_fail_init(ev_fail_alloc_t *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->base.alloc   = ev_fail_alloc;
    ctx->base.free    = ev_fail_free;
    ctx->base.realloc = ev_fail_realloc;
}

void test_eventloop_oom_cleanup(void)
{
    printf("Testing eventloop partial-construction OOM cleanup...\n");

    int failures  = 0;
    int successes = 0;
    for (int fail_at = 1; fail_at <= 8; fail_at++) {
        ev_fail_alloc_t ctx;
        ev_fail_init(&ctx);
        ctx.fail_at = fail_at;

        cobalt_eventloop_t *loop = cobalt_eventloop_create_with_allocator(&ctx.base);
        if (loop) {
            successes++;
            cobalt_eventloop_destroy(loop);
        } else {
            failures++;
        }
        TEST_ASSERT(ctx.live_count == 0);
    }
    TEST_ASSERT(failures >= 3);
    TEST_ASSERT(successes >= 1);

    printf("  Eventloop OOM cleanup: OK\n");
}

#ifndef _WIN32
static int g_mod_original_hits    = 0;
static int g_mod_replacement_hits = 0;
static int g_destroy_fd_hits      = 0;

static void ev_mod_original_cb(cobalt_fd_t fd, cobalt_events_t events, void *user_data)
{
    (void)events;
    (void)user_data;
    char    ch;
    ssize_t n = read(fd, &ch, 1);
    (void)n;
    g_mod_original_hits++;
}

static void ev_mod_replacement_cb(cobalt_fd_t fd, cobalt_events_t events, void *user_data)
{
    (void)events;
    (void)user_data;
    char    ch;
    ssize_t n = read(fd, &ch, 1);
    (void)n;
    g_mod_replacement_hits++;
}

static void ev_destroy_fd_cb(cobalt_fd_t fd, cobalt_events_t events, void *user_data)
{
    (void)fd;
    (void)events;
    (void)user_data;
    g_destroy_fd_hits++;
}
#endif

void test_eventloop_fd_registration_edges(void)
{
#ifndef _WIN32
    printf("Testing eventloop FD rollback and watch preservation...\n");

    ev_fail_alloc_t ctx;
    ev_fail_init(&ctx);
    cobalt_eventloop_t *loop = cobalt_eventloop_create_with_allocator(&ctx.base);
    TEST_ASSERT(loop != NULL);

    int pipefd[2];
    TEST_ASSERT(pipe(pipefd) == 0);

    /* Fail the per-entry allocation: add_fd must not leave a backend watch. */
    ctx.fail_at = ctx.alloc_calls + 1;
    TEST_ASSERT(cobalt_eventloop_add_fd(loop, pipefd[0], POLLIN, ev_mod_original_cb, NULL) == -1);
    ctx.fail_at = 0;
    TEST_ASSERT(cobalt_eventloop_add_fd(loop, pipefd[0], POLLIN, ev_mod_original_cb, NULL) == 0);

    /* Invalid mod_fd must retain the original watch and callback. */
    TEST_ASSERT(cobalt_eventloop_mod_fd(loop, pipefd[0], POLLOUT, NULL, NULL) == -1);
    g_mod_original_hits = 0;
    char byte           = 'a';
    TEST_ASSERT(write(pipefd[1], &byte, 1) == 1);
    TEST_ASSERT(cobalt_eventloop_iteration(loop) == 0);
    TEST_ASSERT(g_mod_original_hits == 1);

    /* Valid mod_fd updates the callback in place without losing the watch. */
    g_mod_replacement_hits = 0;
    TEST_ASSERT(cobalt_eventloop_mod_fd(loop, pipefd[0], POLLIN, ev_mod_replacement_cb, NULL) == 0);
    TEST_ASSERT(write(pipefd[1], &byte, 1) == 1);
    TEST_ASSERT(cobalt_eventloop_iteration(loop) == 0);
    TEST_ASSERT(g_mod_original_hits == 1);
    TEST_ASSERT(g_mod_replacement_hits == 1);

    close(pipefd[0]);
    close(pipefd[1]);
    cobalt_eventloop_destroy(loop);
    TEST_ASSERT(ctx.live_count == 0);

    /* Destroying a loop with live registrations must not touch freed state. */
    loop = cobalt_eventloop_create();
    TEST_ASSERT(loop != NULL);
    TEST_ASSERT(pipe(pipefd) == 0);
    TEST_ASSERT(cobalt_eventloop_add_fd(loop, pipefd[0], POLLIN, ev_destroy_fd_cb, NULL) == 0);
    g_destroy_fd_hits = 0;
    cobalt_eventloop_destroy(loop);
    TEST_ASSERT(g_destroy_fd_hits == 0);
    close(pipefd[0]);
    close(pipefd[1]);

    printf("  Eventloop FD registration edges: OK\n");
#else
    printf("  Skipping eventloop FD registration edges on Windows\n");
#endif
}
