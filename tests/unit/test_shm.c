/**
 * @file test_shm.c
 * @brief Unit tests for platform shared memory primitive (cobalt_shm_t).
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

static void test_shm_create_and_close(void)
{
    printf("Testing cobalt_shm_create and cobalt_shm_close...\n");

    const char *name = "/cobalt_test_shm_create";
    /* Clean up any remnant */
    cobalt_shm_unlink(name);

    cobalt_shm_t *shm = NULL;
    int           rc  = cobalt_shm_create(name, 4096, &shm);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(shm != NULL);

    void *addr = cobalt_shm_get_addr(shm);
    TEST_ASSERT(addr != NULL);

    size_t size = cobalt_shm_get_size(shm);
    TEST_ASSERT(size == 4096);

    /* Write pattern and verify */
    memset(addr, 0xAB, 4096);
    unsigned char *bytes = (unsigned char *)addr;
    TEST_ASSERT(bytes[0] == 0xAB);
    TEST_ASSERT(bytes[2048] == 0xAB);
    TEST_ASSERT(bytes[4095] == 0xAB);

    cobalt_shm_close(shm);

    rc = cobalt_shm_unlink(name);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    printf("  Create and close test passed\n");
}

static void test_shm_open_existing(void)
{
    printf("Testing cobalt_shm_open existing shared memory...\n");

    const char *name = "/cobalt_test_shm_open";
    cobalt_shm_unlink(name);

    cobalt_shm_t *shm_a = NULL;
    int           rc    = cobalt_shm_create(name, 4096, &shm_a);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(shm_a != NULL);

    cobalt_shm_t *shm_dup = NULL;
    int           dup_rc  = cobalt_shm_create(name, 4096, &shm_dup);
    TEST_ASSERT(dup_rc == COBALT_ERROR_ALREADY_EXISTS);
    TEST_ASSERT(shm_dup == NULL);

    uint32_t *magic_a = (uint32_t *)cobalt_shm_get_addr(shm_a);
    TEST_ASSERT(magic_a != NULL);
    *magic_a = 0xDEADBEEF;

    cobalt_shm_t *shm_b = NULL;
    rc                  = cobalt_shm_open(name, &shm_b);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(shm_b != NULL);
    TEST_ASSERT(cobalt_shm_get_size(shm_b) >= 4096);

    uint32_t *magic_b = (uint32_t *)cobalt_shm_get_addr(shm_b);
    TEST_ASSERT(magic_b != NULL);
    TEST_ASSERT(*magic_b == 0xDEADBEEF);

    /* Write from B, observe in A */
    *magic_b = 0xCAFEBABE;
    TEST_ASSERT(*magic_a == 0xCAFEBABE);

    cobalt_shm_close(shm_b);
    cobalt_shm_close(shm_a);

    rc = cobalt_shm_unlink(name);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    printf("  Open existing test passed\n");
}

static void test_shm_invalid_args(void)
{
    printf("Testing cobalt_shm invalid arguments...\n");

    cobalt_shm_t *shm = NULL;

    /* create: NULL name */
    TEST_ASSERT(cobalt_shm_create(NULL, 4096, &shm) == COBALT_ERROR_INVALID_ARGUMENT);

    /* create: size == 0 */
    TEST_ASSERT(cobalt_shm_create("/cobalt_test_shm_zero", 0, &shm) ==
                COBALT_ERROR_INVALID_ARGUMENT);

    /* create: NULL out_shm */
    TEST_ASSERT(cobalt_shm_create("/cobalt_test_shm_null_out", 4096, NULL) ==
                COBALT_ERROR_INVALID_ARGUMENT);

    /* open: NULL name */
    TEST_ASSERT(cobalt_shm_open(NULL, &shm) == COBALT_ERROR_INVALID_ARGUMENT);

    /* open: NULL out_shm */
    TEST_ASSERT(cobalt_shm_open("/cobalt_test_shm_null_out", NULL) ==
                COBALT_ERROR_INVALID_ARGUMENT);

    /* open: non-existent name */
    TEST_ASSERT(cobalt_shm_open("/cobalt_test_nonexistent_xyz", &shm) == COBALT_ERROR_NOT_FOUND);

    /* unlink: NULL name */
    TEST_ASSERT(cobalt_shm_unlink(NULL) == COBALT_ERROR_INVALID_ARGUMENT);

    /* close: NULL handle is safe no-op */
    cobalt_shm_close(NULL);

    /* getters on NULL handle */
    TEST_ASSERT(cobalt_shm_get_addr(NULL) == NULL);
    TEST_ASSERT(cobalt_shm_get_size(NULL) == 0);

    printf("  Invalid arguments test passed\n");
}

static void test_shm_name_formatting(void)
{
    printf("Testing shared memory name without leading slash...\n");

    const char *name = "cobalt_test_shm_noslash";
    cobalt_shm_unlink(name);

    cobalt_shm_t *shm = NULL;
    int           rc  = cobalt_shm_create(name, 1024, &shm);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(shm != NULL);
    TEST_ASSERT(cobalt_shm_get_size(shm) == 1024);

    cobalt_shm_t *shm_open = NULL;
    rc                     = cobalt_shm_open(name, &shm_open);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(shm_open != NULL);

    cobalt_shm_close(shm_open);
    cobalt_shm_close(shm);

    rc = cobalt_shm_unlink(name);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    printf("  Name formatting test passed\n");
}

static void test_notifier_anonymous(void)
{
    printf("Testing cobalt_notifier anonymous...\n");

    cobalt_notifier_t *notif = NULL;
    int                rc    = cobalt_notifier_create(NULL, &notif);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(notif != NULL);

    int fd = cobalt_notifier_get_fd(notif);
#ifndef _WIN32
    TEST_ASSERT(fd >= 0);
#else
    TEST_ASSERT(fd == -1);
#endif

    /* Non-blocking wait returns timeout when no event pending */
    rc = cobalt_notifier_wait(notif, 0);
    TEST_ASSERT(rc == COBALT_ERROR_TIMEOUT);

    /* Signal/notify */
    rc = cobalt_notifier_notify(notif);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    /* Wait with timeout should succeed and drain the event */
    rc = cobalt_notifier_wait(notif, 1000);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    /* Subsequent non-blocking wait returns timeout because it was drained */
    rc = cobalt_notifier_wait(notif, 0);
    TEST_ASSERT(rc == COBALT_ERROR_TIMEOUT);

    /* Multiple notifications coalescing check */
    rc = cobalt_notifier_notify(notif);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    rc = cobalt_notifier_notify(notif);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    /* Wait should succeed and drain */
    rc = cobalt_notifier_wait(notif, 1000);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    rc = cobalt_notifier_wait(notif, 0);
    TEST_ASSERT(rc == COBALT_ERROR_TIMEOUT);

    /* Test infinite timeout wait after notification */
    rc = cobalt_notifier_notify(notif);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    rc = cobalt_notifier_wait(notif, -1);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    cobalt_notifier_destroy(notif);
    printf("  Anonymous notifier test passed\n");
}

static void test_notifier_named(void)
{
    printf("Testing cobalt_notifier named...\n");

    const char *name = "/cobalt_test_notifier_named";

    /* Create named notifier A */
    cobalt_notifier_t *notif_a = NULL;
    int                rc      = cobalt_notifier_create(name, &notif_a);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(notif_a != NULL);

    /* Attempt to create again with same name should fail with ALREADY_EXISTS */
    cobalt_notifier_t *notif_dup = NULL;
    int                dup_rc    = cobalt_notifier_create(name, &notif_dup);
    TEST_ASSERT(dup_rc == COBALT_ERROR_ALREADY_EXISTS);
    TEST_ASSERT(notif_dup == NULL);

    /* Open existing named notifier B */
    cobalt_notifier_t *notif_b = NULL;
    rc                         = cobalt_notifier_open(name, &notif_b);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(notif_b != NULL);

    /* Non-blocking wait in B before notification */
    rc = cobalt_notifier_wait(notif_b, 0);
    TEST_ASSERT(rc == COBALT_ERROR_TIMEOUT);

    /* Notify from A */
    rc = cobalt_notifier_notify(notif_a);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    /* Wait in B returns success */
    rc = cobalt_notifier_wait(notif_b, 1000);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    /* Subsequent wait in B returns timeout (drained) */
    rc = cobalt_notifier_wait(notif_b, 0);
    TEST_ASSERT(rc == COBALT_ERROR_TIMEOUT);

    /* Reverse notification: notify from B, wait in A */
    rc = cobalt_notifier_notify(notif_b);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    rc = cobalt_notifier_wait(notif_a, 1000);
    TEST_ASSERT(rc == COBALT_SUCCESS);

    rc = cobalt_notifier_wait(notif_a, 0);
    TEST_ASSERT(rc == COBALT_ERROR_TIMEOUT);

    /* Close both */
    cobalt_notifier_destroy(notif_b);
    cobalt_notifier_destroy(notif_a);

    /* After creator destroys it, open should return NOT_FOUND */
    cobalt_notifier_t *notif_c = NULL;
    rc                         = cobalt_notifier_open(name, &notif_c);
    TEST_ASSERT(rc == COBALT_ERROR_NOT_FOUND);
    TEST_ASSERT(notif_c == NULL);

    /* Test unslashed name normalization */
    cobalt_notifier_t *notif_noslash = NULL;
    rc = cobalt_notifier_create("cobalt_test_notif_noslash", &notif_noslash);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(notif_noslash != NULL);
    cobalt_notifier_destroy(notif_noslash);

    printf("  Named notifier test passed\n");
}

static void test_notifier_invalid_args(void)
{
    printf("Testing cobalt_notifier invalid arguments...\n");

    cobalt_notifier_t *notif = NULL;

    /* create: NULL out_notif */
    TEST_ASSERT(cobalt_notifier_create(NULL, NULL) == COBALT_ERROR_INVALID_ARGUMENT);
    TEST_ASSERT(cobalt_notifier_create("test_notif", NULL) == COBALT_ERROR_INVALID_ARGUMENT);

    /* create: empty name or root slash */
    TEST_ASSERT(cobalt_notifier_create("", &notif) == COBALT_ERROR_INVALID_ARGUMENT);
    TEST_ASSERT(cobalt_notifier_create("/", &notif) == COBALT_ERROR_INVALID_ARGUMENT);

    /* open: NULL name */
    TEST_ASSERT(cobalt_notifier_open(NULL, &notif) == COBALT_ERROR_INVALID_ARGUMENT);

    /* open: NULL out_notif */
    TEST_ASSERT(cobalt_notifier_open("test_notif", NULL) == COBALT_ERROR_INVALID_ARGUMENT);

    /* open: non-existent name */
    TEST_ASSERT(cobalt_notifier_open("/cobalt_nonexist_notif", &notif) == COBALT_ERROR_NOT_FOUND);

    /* notify: NULL handle */
    TEST_ASSERT(cobalt_notifier_notify(NULL) == COBALT_ERROR_INVALID_ARGUMENT);

    /* wait: NULL handle */
    TEST_ASSERT(cobalt_notifier_wait(NULL, 0) == COBALT_ERROR_INVALID_ARGUMENT);

    /* wait: invalid negative timeout (< -1) */
    int rc = cobalt_notifier_create(NULL, &notif);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(notif != NULL);

    TEST_ASSERT(cobalt_notifier_wait(notif, -2) == COBALT_ERROR_INVALID_ARGUMENT);
    TEST_ASSERT(cobalt_notifier_wait(notif, -100) == COBALT_ERROR_INVALID_ARGUMENT);

    /* get_fd: NULL handle returns -1 */
    TEST_ASSERT(cobalt_notifier_get_fd(NULL) == -1);

    /* destroy: NULL handle is safe no-op */
    cobalt_notifier_destroy(NULL);

    cobalt_notifier_destroy(notif);

    printf("  Invalid arguments test passed\n");
}

/* Test sections split into companion translation units. */
void test_spsc_reserve_commit_peek_consume(void);
void test_spsc_wraparound(void);
void test_spsc_queue_full(void);
void test_spsc_invalid_args(void);
void test_shm_ring_corrupted_headers(void);
void test_mpmc_basic_push_pop(void);
void test_mpmc_queue_full_and_empty(void);
void test_mpmc_multithreaded_contention(void);
void test_mpmc_invalid_args(void);

void test_channel_spsc_lifecycle_and_send_recv(void);
void test_channel_mpmc_lifecycle_and_send_recv(void);
void test_channel_wait_policies(void);
#ifndef _WIN32
void test_channel_eventloop_integration(void);
#endif
void test_channel_send_timeout_full(void);
#ifndef _WIN32
void test_channel_mpmc_eventloop_integration(void);
#endif
void test_channel_invalid_args(void);

#ifndef _WIN32
void test_shm_fork_spsc_stream(void);
void test_shm_fork_mpmc_contention(void);
void test_shm_fork_eventloop_drain(void);
void test_shm_fork_crash_recovery(void);
#else
void test_shm_win_spsc_stream(void);
void test_shm_win_mpmc_contention(void);
void test_shm_win_eventloop_drain(void);
void test_shm_win_crash_recovery(void);
#endif

void test_shm(void)
{
    printf("Testing shared memory primitive (cobalt_shm_t)...\n");
    test_shm_create_and_close();
    test_shm_open_existing();
    test_shm_invalid_args();
    test_shm_name_formatting();
    printf("  Shared memory tests completed successfully!\n\n");

    printf("Testing notification primitive (cobalt_notifier_t)...\n");
    test_notifier_anonymous();
    test_notifier_named();
    test_notifier_invalid_args();
    printf("  Notification tests completed successfully!\n\n");

    printf("Testing lock-free SPSC shared memory ring (cobalt_shm_spsc_t)...\n");
    test_spsc_reserve_commit_peek_consume();
    test_spsc_wraparound();
    test_spsc_queue_full();
    test_spsc_invalid_args();
    test_shm_ring_corrupted_headers();
    printf("  SPSC shared memory ring tests completed successfully!\n\n");

    printf("Testing lock-free MPMC shared memory ring (cobalt_shm_mpmc_t)...\n");
    test_mpmc_basic_push_pop();
    test_mpmc_queue_full_and_empty();
    test_mpmc_multithreaded_contention();
    test_mpmc_invalid_args();
    printf("  MPMC shared memory ring tests completed successfully!\n\n");

    printf("Testing shared memory channel facade (cobalt_shm_channel_t)...\n");
    test_channel_spsc_lifecycle_and_send_recv();
    test_channel_mpmc_lifecycle_and_send_recv();
    test_channel_wait_policies();
#ifndef _WIN32
    test_channel_eventloop_integration();
#endif
    test_channel_send_timeout_full();
#ifndef _WIN32
    test_channel_mpmc_eventloop_integration();
#endif
    test_channel_invalid_args();
    printf("  Shared memory channel facade tests completed successfully!\n\n");

#ifndef _WIN32
    printf("Testing multi-process fork stress and crash recovery...\n");
    test_shm_fork_spsc_stream();
    test_shm_fork_mpmc_contention();
    test_shm_fork_eventloop_drain();
    test_shm_fork_crash_recovery();
    printf("  Multi-process stress and crash recovery tests completed successfully!\n");
#else
    printf("Testing multi-process CreateProcess stress and crash recovery (skeleton)...\n");
    test_shm_win_spsc_stream();
    test_shm_win_mpmc_contention();
    test_shm_win_eventloop_drain();
    test_shm_win_crash_recovery();
    printf("  Multi-process CreateProcess stress and crash recovery tests completed!\n");
#endif
}
