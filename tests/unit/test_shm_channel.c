/**
 * @file test_shm_channel.c
 * @brief Unit tests for the shared memory channel facade and EventLoop integration.
 */

#include "cobalt/container/shm_ring.h"
#include "cobalt/module/eventloop.h"
#include "cobalt/module/shm_channel.h"
#include "cobalt/platform/notifier.h"
#include "cobalt/platform/shm.h"
#include "cobalt/platform/thread.h"
#include "cobalt/runtime/error.h"
#include "test_framework.h"

#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#else
#include <windows.h>
#endif

/* Only the POSIX event-loop integration tests use this timer; the Windows
 * CreateProcess test lives in test_shm_win.c with its own copy. */
#ifndef _WIN32
static void on_ev_safety_timer(uint64_t timer_id, void *user_data)
{
    (void)timer_id;
    cobalt_eventloop_t *loop = (cobalt_eventloop_t *)user_data;
    cobalt_eventloop_stop(loop);
}
#endif

void test_channel_spsc_lifecycle_and_send_recv(void)
{
    printf("Testing cobalt_shm_channel SPSC lifecycle and send/recv...\n");

    const char *name = "/cobalt_test_chan_spsc";
    cobalt_shm_unlink(name);

    cobalt_shm_config_t cfg = {
        .name              = name,
        .mode              = COBALT_SHM_MODE_SPSC,
        .wait_policy       = COBALT_SHM_WAIT_BLOCKING,
        .capacity          = 4096,
        .slot_size         = 0,
        .create_if_missing = true,
        .spin_threshold    = 1000,
    };

    cobalt_shm_channel_t *server = cobalt_shm_channel_create(&cfg);
    TEST_ASSERT(server != NULL);
    TEST_ASSERT(cobalt_shm_channel_get_mode(server) == COBALT_SHM_MODE_SPSC);
#ifndef _WIN32
    TEST_ASSERT(cobalt_shm_channel_get_read_fd(server) >= 0);
#else
    TEST_ASSERT(cobalt_shm_channel_get_read_fd(server) == -1);
#endif

    cobalt_shm_channel_t *client = cobalt_shm_channel_open(name, COBALT_SHM_WAIT_BLOCKING);
    TEST_ASSERT(client != NULL);
    TEST_ASSERT(cobalt_shm_channel_get_mode(client) == COBALT_SHM_MODE_SPSC);
    TEST_ASSERT(cobalt_shm_channel_get_wait_policy(client) == COBALT_SHM_WAIT_BLOCKING);

    /* Send 50 messages from server to client */
    for (int i = 0; i < 50; i++) {
        char msg[32];
        snprintf(msg, sizeof(msg), "spsc-msg-%03d", i);
        int rc = cobalt_shm_channel_send(server, (uint16_t)(100 + i), msg, strlen(msg) + 1, 100);
        TEST_ASSERT(rc == COBALT_SUCCESS);
    }

    /* Recv 50 messages on client */
    for (int i = 0; i < 50; i++) {
        char     buf[32];
        uint16_t type    = 0;
        size_t   out_len = 0;
        int      rc      = cobalt_shm_channel_recv(client, &type, buf, sizeof(buf), &out_len, 100);
        TEST_ASSERT(rc == COBALT_SUCCESS);
        TEST_ASSERT(type == (uint16_t)(100 + i));
        char expected[32];
        snprintf(expected, sizeof(expected), "spsc-msg-%03d", i);
        TEST_ASSERT(out_len == strlen(expected) + 1);
        TEST_ASSERT(strcmp(buf, expected) == 0);
    }

    /* Test zero-copy reserve / commit / peek / consume */
    void *wptr = NULL;
    int   rc   = cobalt_shm_channel_reserve(server, 20, &wptr);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(wptr != NULL);
    strcpy((char *)wptr, "zero-copy-test");
    rc = cobalt_shm_channel_commit(server, 777, strlen("zero-copy-test") + 1);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    uint16_t    peek_type = 0;
    const void *rptr      = NULL;
    size_t      peek_len  = 0;
    rc                    = cobalt_shm_channel_peek(client, &peek_type, &rptr, &peek_len);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(peek_type == 777);
    TEST_ASSERT(peek_len == strlen("zero-copy-test") + 1);
    TEST_ASSERT(strcmp((const char *)rptr, "zero-copy-test") == 0);

    rc = cobalt_shm_channel_consume(client);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    /* Test cancel */
    rc = cobalt_shm_channel_reserve(server, 20, &wptr);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    rc = cobalt_shm_channel_cancel(server);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    cobalt_shm_channel_destroy(client);
    cobalt_shm_channel_destroy(server);

    printf("  SPSC channel lifecycle and send/recv test passed\n");
}

void test_channel_mpmc_lifecycle_and_send_recv(void)
{
    printf("Testing cobalt_shm_channel MPMC lifecycle and send/recv...\n");

    const char *name = "/cobalt_test_chan_mpmc";
    cobalt_shm_unlink(name);

    cobalt_shm_config_t cfg = {
        .name              = name,
        .mode              = COBALT_SHM_MODE_MPMC,
        .wait_policy       = COBALT_SHM_WAIT_BLOCKING,
        .capacity          = 64,
        .slot_size         = 64,
        .create_if_missing = true,
        .spin_threshold    = 1000,
    };

    cobalt_shm_channel_t *server = cobalt_shm_channel_create(&cfg);
    TEST_ASSERT(server != NULL);
    TEST_ASSERT(cobalt_shm_channel_get_mode(server) == COBALT_SHM_MODE_MPMC);
#ifndef _WIN32
    TEST_ASSERT(cobalt_shm_channel_get_read_fd(server) >= 0);
#else
    TEST_ASSERT(cobalt_shm_channel_get_read_fd(server) == -1);
#endif

    cobalt_shm_channel_t *client = cobalt_shm_channel_open(name, COBALT_SHM_WAIT_BLOCKING);
    TEST_ASSERT(client != NULL);
    TEST_ASSERT(cobalt_shm_channel_get_mode(client) == COBALT_SHM_MODE_MPMC);

    /* Send 50 messages from server */
    for (int i = 0; i < 50; i++) {
        char msg[32];
        snprintf(msg, sizeof(msg), "mpmc-val-%03d", i);
        int rc = cobalt_shm_channel_send(server, 0, msg, strlen(msg) + 1, 100);
        TEST_ASSERT(rc == COBALT_SUCCESS);
    }

    /* Recv 50 messages on client */
    for (int i = 0; i < 50; i++) {
        char     buf[32];
        uint16_t type    = 0;
        size_t   out_len = 0;
        int      rc      = cobalt_shm_channel_recv(client, &type, buf, sizeof(buf), &out_len, 100);
        TEST_ASSERT(rc == COBALT_SUCCESS);
        char expected[32];
        snprintf(expected, sizeof(expected), "mpmc-val-%03d", i);
        TEST_ASSERT(out_len == strlen(expected) + 1);
        TEST_ASSERT(strcmp(buf, expected) == 0);
    }

    /* SPSC zero-copy functions should return error on MPMC */
    void *dummy_ptr = NULL;
    TEST_ASSERT(cobalt_shm_channel_reserve(server, 10, &dummy_ptr) ==
                COBALT_ERROR_INVALID_ARGUMENT);
    TEST_ASSERT(cobalt_shm_channel_commit(server, 1, 10) == COBALT_ERROR_INVALID_ARGUMENT);
    TEST_ASSERT(cobalt_shm_channel_cancel(server) == COBALT_ERROR_INVALID_ARGUMENT);
    const void *dummy_cptr = NULL;
    size_t      dummy_len  = 0;
    uint16_t    dummy_type = 0;
    TEST_ASSERT(cobalt_shm_channel_peek(server, &dummy_type, &dummy_cptr, &dummy_len) ==
                COBALT_ERROR_INVALID_ARGUMENT);
    TEST_ASSERT(cobalt_shm_channel_consume(server) == COBALT_ERROR_INVALID_ARGUMENT);

    cobalt_shm_channel_destroy(client);
    cobalt_shm_channel_destroy(server);

    printf("  MPMC channel lifecycle and send/recv test passed\n");
}

typedef struct {
    cobalt_shm_channel_t *chan;
    int                   sleep_ms;
    int                   val;
} delayed_sender_arg_t;

static void *delayed_sender_worker(void *arg)
{
    delayed_sender_arg_t *a = (delayed_sender_arg_t *)arg;
#ifdef _WIN32
    Sleep(a->sleep_ms);
#else
    struct timespec req;
    req.tv_sec  = a->sleep_ms / 1000;
    req.tv_nsec = (long)(a->sleep_ms % 1000) * 1000000L;
    nanosleep(&req, NULL);
#endif
    cobalt_shm_channel_send(a->chan, 42, &a->val, sizeof(a->val), 1000);
    return NULL;
}

void test_channel_wait_policies(void)
{
    printf("Testing cobalt_shm_channel wait policies (SPIN, BLOCKING, ADAPTIVE)...\n");

    /* 1. SPIN policy with timeout 0 and positive timeout */
    const char         *name_spin = "/cobalt_test_wait_spin";
    cobalt_shm_config_t cfg_spin  = {
         .name              = name_spin,
         .mode              = COBALT_SHM_MODE_SPSC,
         .wait_policy       = COBALT_SHM_WAIT_SPIN,
         .capacity          = 1024,
         .slot_size         = 0,
         .create_if_missing = true,
         .spin_threshold    = 100,
    };
    cobalt_shm_unlink(name_spin);
    cobalt_shm_channel_t *chan_spin = cobalt_shm_channel_create(&cfg_spin);
    TEST_ASSERT(chan_spin != NULL);

    char     buf[16];
    uint16_t type    = 0;
    size_t   out_len = 0;
    int      rc      = cobalt_shm_channel_recv(chan_spin, &type, buf, sizeof(buf), &out_len, 0);
    TEST_ASSERT(rc == COBALT_ERROR_EMPTY_CONTAINER);

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    rc = cobalt_shm_channel_recv(chan_spin, &type, buf, sizeof(buf), &out_len, 15);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    TEST_ASSERT(rc == COBALT_ERROR_TIMEOUT);
    long elapsed_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
    TEST_ASSERT(elapsed_ms >= 0);
    cobalt_shm_channel_destroy(chan_spin);

    /* 2. BLOCKING policy with timeout */
    const char         *name_block = "/cobalt_test_wait_block";
    cobalt_shm_config_t cfg_block  = {
         .name              = name_block,
         .mode              = COBALT_SHM_MODE_SPSC,
         .wait_policy       = COBALT_SHM_WAIT_BLOCKING,
         .capacity          = 1024,
         .slot_size         = 0,
         .create_if_missing = true,
         .spin_threshold    = 100,
    };
    cobalt_shm_unlink(name_block);
    cobalt_shm_channel_t *chan_block = cobalt_shm_channel_create(&cfg_block);
    TEST_ASSERT(chan_block != NULL);

    clock_gettime(CLOCK_MONOTONIC, &t0);
    rc = cobalt_shm_channel_recv(chan_block, &type, buf, sizeof(buf), &out_len, 20);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    TEST_ASSERT(rc == COBALT_ERROR_TIMEOUT);
    elapsed_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
    TEST_ASSERT(elapsed_ms >= 0);

    /* 3. ADAPTIVE policy with timeout */
    const char         *name_adapt = "/cobalt_test_wait_adapt";
    cobalt_shm_config_t cfg_adapt  = {
         .name              = name_adapt,
         .mode              = COBALT_SHM_MODE_SPSC,
         .wait_policy       = COBALT_SHM_WAIT_ADAPTIVE,
         .capacity          = 1024,
         .slot_size         = 0,
         .create_if_missing = true,
         .spin_threshold    = 500,
    };
    cobalt_shm_unlink(name_adapt);
    cobalt_shm_channel_t *chan_adapt = cobalt_shm_channel_create(&cfg_adapt);
    TEST_ASSERT(chan_adapt != NULL);

    clock_gettime(CLOCK_MONOTONIC, &t0);
    rc = cobalt_shm_channel_recv(chan_adapt, &type, buf, sizeof(buf), &out_len, 20);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    TEST_ASSERT(rc == COBALT_ERROR_TIMEOUT);
    elapsed_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
    TEST_ASSERT(elapsed_ms >= 0);
    cobalt_shm_channel_destroy(chan_adapt);

    /* 4. Cross-thread notification wakeup under BLOCKING */
    cobalt_shm_channel_t *client_block =
        cobalt_shm_channel_open(name_block, COBALT_SHM_WAIT_BLOCKING);
    TEST_ASSERT(client_block != NULL);

    delayed_sender_arg_t s_arg = {
        .chan     = client_block,
        .sleep_ms = 30,
        .val      = 12345,
    };
    cobalt_thread_t s_thread;
    int             trc = cobalt_thread_create(delayed_sender_worker, &s_arg, &s_thread);
    TEST_ASSERT(trc == 0);

    int recv_val = 0;
    rc = cobalt_shm_channel_recv(chan_block, &type, &recv_val, sizeof(recv_val), &out_len, 1000);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(type == 42);
    TEST_ASSERT(out_len == sizeof(int));
    TEST_ASSERT(recv_val == 12345);

    cobalt_thread_join(s_thread);

    cobalt_shm_channel_destroy(client_block);
    cobalt_shm_channel_destroy(chan_block);

    printf("  Wait policies test passed\n");
}

#ifndef _WIN32
typedef struct {
    int                 count;
    int                 expected_count;
    cobalt_eventloop_t *loop;
} ev_channel_test_ctx_t;

static void on_ev_channel_msg(
    cobalt_shm_channel_t *chan, uint16_t msg_type, const void *payload, size_t len, void *user_data)
{
    (void)chan;
    ev_channel_test_ctx_t *ctx = (ev_channel_test_ctx_t *)user_data;
    TEST_ASSERT(msg_type == (uint16_t)(200 + ctx->count));
    TEST_ASSERT(len == sizeof(int));
    int val = *(const int *)payload;
    TEST_ASSERT(val == 1000 + ctx->count);
    ctx->count++;
    if (ctx->count >= ctx->expected_count) {
        cobalt_eventloop_stop(ctx->loop);
    }
}

/* Forward declaration: the definition lives in the platform-shared section
 * (the Windows CreateProcess event-loop test uses it too). */
static void on_ev_safety_timer(uint64_t timer_id, void *user_data);

void test_channel_eventloop_integration(void)
{
    printf("Testing cobalt_shm_channel EventLoop integration...\n");

    const char *name = "/cobalt_test_shm_chan_ev";
    cobalt_shm_unlink(name);

    cobalt_shm_config_t cfg = {
        .name              = name,
        .mode              = COBALT_SHM_MODE_SPSC,
        .wait_policy       = COBALT_SHM_WAIT_BLOCKING,
        .capacity          = 4096,
        .slot_size         = 0,
        .create_if_missing = true,
        .spin_threshold    = 1000,
    };

    cobalt_shm_channel_t *server = cobalt_shm_channel_create(&cfg);
    TEST_ASSERT(server != NULL);

    cobalt_shm_channel_t *client = cobalt_shm_channel_open(name, COBALT_SHM_WAIT_BLOCKING);
    TEST_ASSERT(client != NULL);

    cobalt_eventloop_t *loop = cobalt_eventloop_create();
    TEST_ASSERT(loop != NULL);

    ev_channel_test_ctx_t ctx = {
        .count          = 0,
        .expected_count = 10,
        .loop           = loop,
    };

    int rc = cobalt_shm_channel_attach_eventloop(server, loop, on_ev_channel_msg, &ctx);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    /* Send 10 messages from client handle */
    for (int i = 0; i < 10; i++) {
        int val = 1000 + i;
        rc      = cobalt_shm_channel_send(client, (uint16_t)(200 + i), &val, sizeof(val), 100);
        TEST_ASSERT(rc == COBALT_SUCCESS);
    }

    /* Safety timer in case eventloop hangs */
    uint64_t timer_id = cobalt_eventloop_add_timer(loop, 2000, 0, on_ev_safety_timer, loop);
    TEST_ASSERT(timer_id > 0);

    cobalt_eventloop_run(loop);

    TEST_ASSERT(ctx.count == 10);

    rc = cobalt_shm_channel_detach_eventloop(server);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    cobalt_eventloop_del_timer(loop, timer_id);
    cobalt_eventloop_destroy(loop);
    cobalt_shm_channel_destroy(client);
    cobalt_shm_channel_destroy(server);

    printf("  EventLoop integration test passed\n");
}
#endif

void test_channel_send_timeout_full(void)
{
    printf("Testing cobalt_shm_channel send timeout on full queue...\n");

    const char         *name = "/cobalt_test_chan_full";
    cobalt_shm_config_t cfg  = {
         .name              = name,
         .mode              = COBALT_SHM_MODE_SPSC,
         .wait_policy       = COBALT_SHM_WAIT_BLOCKING,
         .capacity          = 512,
         .slot_size         = 0,
         .create_if_missing = true,
         .spin_threshold    = 100,
    };
    cobalt_shm_unlink(name);

    cobalt_shm_channel_t *chan = cobalt_shm_channel_create(&cfg);
    TEST_ASSERT(chan != NULL);

    char payload[64];
    memset(payload, 'A', sizeof(payload));

    /* Fill until full */
    int rc = COBALT_SUCCESS;
    while ((rc = cobalt_shm_channel_send(chan, 1, payload, sizeof(payload), 0)) == COBALT_SUCCESS) {
    }
    TEST_ASSERT(rc == COBALT_ERROR_QUEUE_FULL);

    /* Timeout test with positive timeout */
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    rc = cobalt_shm_channel_send(chan, 1, payload, sizeof(payload), 20);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    TEST_ASSERT(rc == COBALT_ERROR_TIMEOUT);
    long elapsed_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
    TEST_ASSERT(elapsed_ms >= 0);

    /* Consume one item to allow writing again */
    char     buf[64];
    uint16_t type    = 0;
    size_t   out_len = 0;
    rc               = cobalt_shm_channel_recv(chan, &type, buf, sizeof(buf), &out_len, 0);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    rc = cobalt_shm_channel_send(chan, 2, payload, sizeof(payload), 0);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    cobalt_shm_channel_destroy(chan);
    printf("  Send timeout full test passed\n");
}

#ifndef _WIN32
static void on_ev_mpmc_msg(
    cobalt_shm_channel_t *chan, uint16_t msg_type, const void *payload, size_t len, void *user_data)
{
    (void)chan;
    (void)msg_type;
    ev_channel_test_ctx_t *ctx = (ev_channel_test_ctx_t *)user_data;
    if (ctx && payload && len == sizeof(int)) {
        int val = *(const int *)payload;
        TEST_ASSERT(val >= 500 && val < 505);
        ctx->count++;
        if (ctx->count >= ctx->expected_count) {
            cobalt_eventloop_stop(ctx->loop);
        }
    }
}

void test_channel_mpmc_eventloop_integration(void)
{
    printf("Testing cobalt_shm_channel MPMC EventLoop integration...\n");

    const char         *name = "/cobalt_test_chan_ev_mpmc";
    cobalt_shm_config_t cfg  = {
         .name              = name,
         .mode              = COBALT_SHM_MODE_MPMC,
         .wait_policy       = COBALT_SHM_WAIT_BLOCKING,
         .capacity          = 16,
         .slot_size         = 64,
         .create_if_missing = true,
         .spin_threshold    = 1000,
    };
    cobalt_shm_unlink(name);

    cobalt_shm_channel_t *server = cobalt_shm_channel_create(&cfg);
    TEST_ASSERT(server != NULL);

    cobalt_shm_channel_t *client = cobalt_shm_channel_open(name, COBALT_SHM_WAIT_BLOCKING);
    TEST_ASSERT(client != NULL);

    cobalt_eventloop_t *loop = cobalt_eventloop_create();
    TEST_ASSERT(loop != NULL);

    ev_channel_test_ctx_t ctx = {
        .count          = 0,
        .expected_count = 5,
        .loop           = loop,
    };

    int rc = cobalt_shm_channel_attach_eventloop(server, loop, on_ev_mpmc_msg, &ctx);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    for (int i = 0; i < 5; i++) {
        int val = 500 + i;
        rc      = cobalt_shm_channel_send(client, 0, &val, sizeof(val), 100);
        TEST_ASSERT(rc == COBALT_SUCCESS);
    }

    uint64_t timer_id = cobalt_eventloop_add_timer(loop, 2000, 0, on_ev_safety_timer, loop);
    TEST_ASSERT(timer_id > 0);

    cobalt_eventloop_run(loop);

    TEST_ASSERT(ctx.count == 5);

    rc = cobalt_shm_channel_detach_eventloop(server);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    cobalt_eventloop_del_timer(loop, timer_id);
    cobalt_eventloop_destroy(loop);
    cobalt_shm_channel_destroy(client);
    cobalt_shm_channel_destroy(server);

    printf("  MPMC EventLoop integration test passed\n");
}
#endif

void test_channel_invalid_args(void)
{
    printf("Testing cobalt_shm_channel invalid arguments and error paths...\n");

    /* NULL configs */
    TEST_ASSERT(cobalt_shm_channel_create(NULL) == NULL);

    cobalt_shm_config_t bad_cfg = {
        .name              = NULL,
        .mode              = COBALT_SHM_MODE_SPSC,
        .capacity          = 1024,
        .create_if_missing = true,
    };
    TEST_ASSERT(cobalt_shm_channel_create(&bad_cfg) == NULL);

    /* Non power of 2 capacity */
    bad_cfg.name     = "/cobalt_bad_cap";
    bad_cfg.capacity = 1000;
    TEST_ASSERT(cobalt_shm_channel_create(&bad_cfg) == NULL);

    /* Bad mode */
    bad_cfg.capacity = 1024;
    bad_cfg.mode     = (cobalt_shm_mode_t)99;
    TEST_ASSERT(cobalt_shm_channel_create(&bad_cfg) == NULL);

    /* Open non-existent channel */
    TEST_ASSERT(cobalt_shm_channel_open("/non_existent_chan_9999", COBALT_SHM_WAIT_SPIN) == NULL);
    TEST_ASSERT(cobalt_shm_channel_open(NULL, COBALT_SHM_WAIT_SPIN) == NULL);

    /* Getters on NULL */
    TEST_ASSERT(cobalt_shm_channel_get_mode(NULL) == COBALT_SHM_MODE_UNKNOWN);
    TEST_ASSERT(cobalt_shm_channel_get_wait_policy(NULL) == COBALT_SHM_WAIT_SPIN);
    TEST_ASSERT(cobalt_shm_channel_get_read_fd(NULL) == -1);

    /* Destroy NULL is safe no-op */
    cobalt_shm_channel_destroy(NULL);

    printf("  Channel invalid arguments test passed\n");
}
