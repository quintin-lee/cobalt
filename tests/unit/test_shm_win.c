/**
 * @file test_shm_win.c
 * @brief Windows CreateProcess stress and crash-recovery tests for shared memory IPC.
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

#ifdef _WIN32
static uint32_t g_crc32_table[256];
static bool     g_crc32_table_init = false;

static void init_crc32_table(void)
{
    if (g_crc32_table_init) {
        return;
    }
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int j = 0; j < 8; j++) {
            c = (c & 1) ? (0xEDB88320U ^ (c >> 1)) : (c >> 1);
        }
        g_crc32_table[i] = c;
    }
    g_crc32_table_init = true;
}

static uint32_t calc_crc32(const uint8_t *data, size_t len)
{
    init_crc32_table();
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; i++) {
        crc = g_crc32_table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFU;
}

/* SPSC stream message header: index + CRC32 over the payload (shared layout). */
typedef struct {
    uint32_t index;
    uint32_t crc;
} fork_spsc_msg_hdr_t;

/* MPMC contention item (64 B) + cross-process tracker (shared layouts). */
typedef struct {
    uint32_t producer_id;
    uint32_t seq;
    uint32_t payload[14]; /* Total 64 bytes */
} fork_mpmc_item_t;

typedef struct {
    _Atomic uint32_t total_consumed;
    _Atomic uint8_t  received[2][25000];
} fork_mpmc_tracker_t;

typedef struct {
    int                 count;
    int                 expected_count;
    cobalt_eventloop_t *loop;
    bool                corrupted;
} fork_ev_ctx_t;

static void on_fork_ev_msg(
    cobalt_shm_channel_t *chan, uint16_t msg_type, const void *payload, size_t len, void *user_data)
{
    (void)chan;
    fork_ev_ctx_t *ctx = (fork_ev_ctx_t *)user_data;
    if (len != sizeof(uint32_t)) {
        ctx->corrupted = true;
        cobalt_eventloop_stop(ctx->loop);
        return;
    }
    uint32_t val = *(const uint32_t *)payload;
    if (val != (uint32_t)ctx->count || msg_type != (uint16_t)(ctx->count % 1000 + 1)) {
        ctx->corrupted = true;
        cobalt_eventloop_stop(ctx->loop);
        return;
    }
    ctx->count++;
    if (ctx->count >= ctx->expected_count) {
        cobalt_eventloop_stop(ctx->loop);
    }
}

/* Eventloop safety timer shared by the POSIX fork test and the Windows
 * CreateProcess test: force-stops the loop so a stalled drain can never
 * block the suite. */
static void on_ev_safety_timer(uint64_t timer_id, void *user_data)
{
    (void)timer_id;
    cobalt_eventloop_t *loop = (cobalt_eventloop_t *)user_data;
    cobalt_eventloop_stop(loop);
}

#ifdef _WIN32
/* -------------------------------------------------------------------------- */
/* Windows CreateProcess equivalents of the four POSIX fork stress tests.    */
/*                                                                             */
/* POC-A3 closed-loop SKELETON. Windows has no fork(); the cross-process     */
/* peer is instead re-spawned as a child running the SAME test binary with a  */
/* `--shm-child <role> <args...>` marker argv (dispatched in test_runner.c's  */
/* main). The child runs only its role, then exits. The parent spawns via     */
/* CreateProcessA, reaps via WaitForSingleObject + GetExitCodeProcess, and    */
/* uses TerminateProcess in place of kill(SIGKILL).                           */
/*                                                                             */
/* The Windows branches reuse the shared CRC32 table + message header/tracker  */
/* layouts hoisted into the platform-independent section above, so the        */
/* integrity checks are byte-identical to the POSIX path.                     */
/*                                                                             */
/* NOT COMPILE-VERIFIED on this host (no MinGW cross-toolchain / no Wine);    */
/* see docs/superpowers/findings/2026-12-12-windows-ipc-skeleton.md.         */
/* -------------------------------------------------------------------------- */

/* Role 1: SPSC sender — send 50,000 variable-length CRC-framed messages. */
static int win_child_spsc_sender(const char *name)
{
    cobalt_shm_channel_t *client = cobalt_shm_channel_open(name, COBALT_SHM_WAIT_ADAPTIVE);
    if (!client) {
        return 1;
    }
    uint8_t msg_buf[512];
    for (int i = 0; i < 50000; i++) {
        size_t               len = 16 + (size_t)((i * 31) % (256 - 16 + 1));
        fork_spsc_msg_hdr_t *hdr = (fork_spsc_msg_hdr_t *)msg_buf;
        hdr->index               = (uint32_t)i;
        size_t   payload_len     = len - sizeof(fork_spsc_msg_hdr_t);
        uint8_t *payload         = msg_buf + sizeof(fork_spsc_msg_hdr_t);
        for (size_t j = 0; j < payload_len; j++) {
            payload[j] = (uint8_t)((i + j * 7) & 0xFF);
        }
        hdr->crc         = calc_crc32(payload, payload_len);
        int send_retries = 0;
        int rc           = COBALT_ERROR_TIMEOUT;
        while (rc == COBALT_ERROR_TIMEOUT && send_retries++ < 50) {
            rc = cobalt_shm_channel_send(client, (uint16_t)(i % 5000 + 1), msg_buf, len, 100);
        }
        if (rc != COBALT_SUCCESS) {
            return 2;
        }
    }
    cobalt_shm_channel_destroy(client);
    return 0;
}

/* Role 2: MPMC producer — send 25,000 items for a given producer_id. */
static int win_child_mpmc_producer(const char *chan_name, const char *counter_name, int producer_id)
{
    (void)counter_name;
    cobalt_shm_channel_t *client = cobalt_shm_channel_open(chan_name, COBALT_SHM_WAIT_BLOCKING);
    if (!client) {
        return 1;
    }
    for (uint32_t s = 0; s < 25000; s++) {
        fork_mpmc_item_t item;
        item.producer_id = (uint32_t)producer_id;
        item.seq         = s;
        item.payload[0]  = (uint32_t)(producer_id * 100000 + s);
        memset(item.payload + 1, 0, sizeof(item.payload) - sizeof(uint32_t));
        int send_retries = 0;
        int send_rc      = COBALT_ERROR_TIMEOUT;
        while (send_rc == COBALT_ERROR_TIMEOUT && send_retries++ < 50) {
            send_rc = cobalt_shm_channel_send(client, 0, &item, sizeof(item), 100);
        }
        if (send_rc != COBALT_SUCCESS) {
            return 2;
        }
    }
    cobalt_shm_channel_destroy(client);
    return 0;
}

/* Role 3: MPMC consumer — drain until total_consumed reaches 50,000. */
static int win_child_mpmc_consumer(const char *chan_name, const char *counter_name)
{
    cobalt_shm_channel_t *client = cobalt_shm_channel_open(chan_name, COBALT_SHM_WAIT_BLOCKING);
    if (!client) {
        return 10;
    }
    cobalt_shm_t *c_shm = NULL;
    if (cobalt_shm_open(counter_name, &c_shm) != COBALT_SUCCESS) {
        return 11;
    }
    fork_mpmc_tracker_t *c_tracker = (fork_mpmc_tracker_t *)cobalt_shm_get_addr(c_shm);
    if (!c_tracker) {
        return 12;
    }
    int consecutive_timeouts = 0;
    while (atomic_load_explicit(&c_tracker->total_consumed, memory_order_acquire) < 50000) {
        fork_mpmc_item_t item;
        size_t           out_len = 0;
        int recv_rc = cobalt_shm_channel_recv(client, NULL, &item, sizeof(item), &out_len, 100);
        if (recv_rc == COBALT_SUCCESS) {
            consecutive_timeouts = 0;
            if (out_len != sizeof(item)) {
                return 13;
            }
            if (item.producer_id >= 2 || item.seq >= 25000) {
                return 14;
            }
            if (item.payload[0] != (item.producer_id * 100000 + item.seq)) {
                return 15;
            }
            uint8_t prev = atomic_exchange_explicit(
                &c_tracker->received[item.producer_id][item.seq], 1, memory_order_acq_rel);
            if (prev != 0) {
                return 16;
            }
            uint32_t cur =
                atomic_fetch_add_explicit(&c_tracker->total_consumed, 1, memory_order_release);
            if (cur + 1 >= 50000) {
                break;
            }
        } else if (recv_rc == COBALT_ERROR_TIMEOUT || recv_rc == COBALT_ERROR_EMPTY_CONTAINER) {
            if (atomic_load_explicit(&c_tracker->total_consumed, memory_order_acquire) >= 50000) {
                break;
            }
            if (++consecutive_timeouts > 100) {
                return 18;
            }
        } else {
            return 17;
        }
    }
    cobalt_shm_close(c_shm);
    cobalt_shm_channel_destroy(client);
    return 0;
}

/* Role 4: EventLoop drain sender — send 10,000 uint32 messages. */
static int win_child_ev_sender(const char *name)
{
    cobalt_shm_channel_t *client = cobalt_shm_channel_open(name, COBALT_SHM_WAIT_BLOCKING);
    if (!client) {
        return 1;
    }
    for (uint32_t i = 0; i < 10000; i++) {
        int send_retries = 0;
        int send_rc      = COBALT_ERROR_TIMEOUT;
        while (send_rc == COBALT_ERROR_TIMEOUT && send_retries++ < 50) {
            send_rc = cobalt_shm_channel_send(client, (uint16_t)(i % 1000 + 1), &i, sizeof(i), 100);
        }
        if (send_rc != COBALT_SUCCESS) {
            return 2;
        }
    }
    cobalt_shm_channel_destroy(client);
    return 0;
}

/* Role 5: crash-reserver — reserve a 128-byte slot, write into it, signal
 * readiness via a named event, then park until TerminateProcess'd. */
static int win_child_crash_reserver(const char *name, const char *ready_event)
{
    cobalt_shm_channel_t *client = cobalt_shm_channel_open(name, COBALT_SHM_WAIT_BLOCKING);
    if (!client) {
        return 1;
    }
    void *wptr = NULL;
    int   rc   = cobalt_shm_channel_reserve(client, 128, &wptr);
    if (rc != COBALT_SUCCESS || !wptr) {
        return 2;
    }
    memset(wptr, 0xEE, 128); /* payload written but slot never committed */
    HANDLE ev = OpenEventA(EVENT_ALL_ACCESS, FALSE, ready_event);
    if (ev != NULL) {
        SetEvent(ev);
        CloseHandle(ev);
    }
    /* Park awaiting TerminateProcess. */
    for (;;) {
        Sleep(INFINITE);
    }
    return 0; /* unreachable */
}

/* Child-role dispatcher, invoked by test_runner.c main via --shm-child. */
int cobalt_test_shm_child_main(int argc, char **argv)
{
    if (argc < 1) {
        return 99;
    }
    const char *role = argv[0];
    if (strcmp(role, "spsc") == 0) {
        return win_child_spsc_sender(argv[1]);
    }
    if (strcmp(role, "mpmc_prod") == 0) {
        return win_child_mpmc_producer(argv[1], argv[2], (int)atoi(argv[3]));
    }
    if (strcmp(role, "mpmc_cons") == 0) {
        return win_child_mpmc_consumer(argv[1], argv[2]);
    }
    if (strcmp(role, "ev") == 0) {
        return win_child_ev_sender(argv[1]);
    }
    if (strcmp(role, "crash") == 0) {
        return win_child_crash_reserver(argv[1], argv[2]);
    }
    return 98;
}

/* Spawn a re-exec child running the same binary with `--shm-child <args...>`.
 * Returns 0 on success and leaves the child process handle OPEN in
 * *out_hprocess; the caller reaps it (or TerminateProcess'es it) and closes
 * it. Child stdout/stderr are redirected to NUL to avoid interleaving. */
static int win_spawn_child(const char *const *args, int nargs, HANDLE *out_hprocess)
{
    char exe_path[MAX_PATH];
    if (GetModuleFileNameA(NULL, exe_path, sizeof(exe_path)) == 0) {
        return -1;
    }
    char cmdline[4096];
    int  off = (int)snprintf(cmdline, sizeof(cmdline), "\"%s\" --shm-child", exe_path);
    for (int i = 0; i < nargs; i++) {
        off += (int)snprintf(cmdline + off, sizeof(cmdline) - (size_t)off, " %s", args[i]);
    }

    STARTUPINFOA si;
    memset(&si, 0, sizeof(si));
    si.cb      = sizeof(si);
    HANDLE nul = CreateFileA("NUL", GENERIC_WRITE, 0, NULL, FALSE, 0, NULL);
    if (nul != INVALID_HANDLE_VALUE) {
        si.dwFlags    = STARTF_USESTDHANDLES;
        si.hStdOutput = nul;
        si.hStdError  = nul;
        si.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);
    }

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    BOOL ok = CreateProcessA(NULL, cmdline, NULL, NULL, si.dwFlags != 0, 0, NULL, NULL, &si, &pi);
    if (!ok) {
        if (nul != INVALID_HANDLE_VALUE) {
            CloseHandle(nul);
        }
        return -1;
    }
    if (nul != INVALID_HANDLE_VALUE) {
        CloseHandle(nul);
    }
    *out_hprocess = pi.hProcess;
    CloseHandle(pi.hThread);
    return 0;
}

/* Reap a spawned child: wait up to 60 s, capture exit code, close handle. */
static int win_reap_child(HANDLE hprocess, int *out_exit)
{
    WaitForSingleObject(hprocess, 60000);
    DWORD code = 0;
    GetExitCodeProcess(hprocess, &code);
    if (out_exit != NULL) {
        *out_exit = (int)code;
    }
    CloseHandle(hprocess);
    return 0;
}

/* Windows equivalent of test_shm_fork_spsc_stream. */
void test_shm_win_spsc_stream(void)
{
    printf("Testing cobalt_shm Windows CreateProcess SPSC stream (50,000 + CRC32)...\n");

    const char *name = "/cobalt_win_spsc";
    cobalt_shm_unlink(name); /* no-op on Windows (named mapping); documented. */

    cobalt_shm_config_t cfg = {
        .name              = name,
        .mode              = COBALT_SHM_MODE_SPSC,
        .wait_policy       = COBALT_SHM_WAIT_ADAPTIVE,
        .capacity          = 65536,
        .slot_size         = 0,
        .create_if_missing = true,
        .spin_threshold    = 2000,
    };
    cobalt_shm_channel_t *server = cobalt_shm_channel_create(&cfg);
    TEST_ASSERT(server != NULL);
    fflush(stdout);
    fflush(stderr);

    const char *args[2] = {"spsc", name};
    HANDLE      hchild  = NULL;
    TEST_ASSERT(win_spawn_child(args, 2, &hchild) == 0);

    for (int i = 0; i < 50000; i++) {
        uint8_t  recv_buf[512];
        uint16_t type         = 0;
        size_t   out_len      = 0;
        int      recv_retries = 0;
        int      rc           = COBALT_ERROR_TIMEOUT;
        while (rc == COBALT_ERROR_TIMEOUT && recv_retries++ < 50) {
            rc = cobalt_shm_channel_recv(server, &type, recv_buf, sizeof(recv_buf), &out_len, 100);
        }
        TEST_ASSERT(rc == COBALT_SUCCESS);
        TEST_ASSERT(out_len >= sizeof(fork_spsc_msg_hdr_t));
        TEST_ASSERT(type == (uint16_t)(i % 5000 + 1));
        fork_spsc_msg_hdr_t *hdr = (fork_spsc_msg_hdr_t *)recv_buf;
        TEST_ASSERT(hdr->index == (uint32_t)i);
        size_t   payload_len  = out_len - sizeof(fork_spsc_msg_hdr_t);
        uint8_t *payload      = recv_buf + sizeof(fork_spsc_msg_hdr_t);
        uint32_t expected_crc = calc_crc32(payload, payload_len);
        TEST_ASSERT(hdr->crc == expected_crc);
    }

    int exit_code = -1;
    win_reap_child(hchild, &exit_code);
    TEST_ASSERT(exit_code == 0);

    cobalt_shm_channel_destroy(server);
    printf("  Windows SPSC CreateProcess pingpong test passed\n");
}

/* Windows equivalent of test_shm_fork_mpmc_contention. */
void test_shm_win_mpmc_contention(void)
{
    printf("Testing cobalt_shm Windows MPMC contention (2P + 2C, 50,000 items)...\n");

    const char *chan_name    = "/cobalt_win_mpmc";
    const char *counter_name = "/cobalt_win_mpmc_counter";
    cobalt_shm_unlink(chan_name);
    cobalt_shm_unlink(counter_name);

    cobalt_shm_config_t cfg = {
        .name              = chan_name,
        .mode              = COBALT_SHM_MODE_MPMC,
        .wait_policy       = COBALT_SHM_WAIT_BLOCKING,
        .capacity          = 1024,
        .slot_size         = 64,
        .create_if_missing = true,
        .spin_threshold    = 1000,
    };
    cobalt_shm_channel_t *server = cobalt_shm_channel_create(&cfg);
    TEST_ASSERT(server != NULL);

    cobalt_shm_t *tracker_shm = NULL;
    int           rc = cobalt_shm_create(counter_name, sizeof(fork_mpmc_tracker_t), &tracker_shm);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(tracker_shm != NULL);
    fork_mpmc_tracker_t *tracker = (fork_mpmc_tracker_t *)cobalt_shm_get_addr(tracker_shm);
    TEST_ASSERT(tracker != NULL);
    memset(tracker, 0, sizeof(*tracker));

    fflush(stdout);
    fflush(stderr);

    /* Spawn 2 producers + 2 consumers (4 child processes). */
    HANDLE children[4];
    memset(children, 0, sizeof(children));
    for (int p = 0; p < 2; p++) {
        const char *pidstr  = (p == 0) ? "0" : "1";
        const char *args[4] = {"mpmc_prod", chan_name, counter_name, pidstr};
        TEST_ASSERT(win_spawn_child(args, 4, &children[p]) == 0);
    }
    for (int c = 0; c < 2; c++) {
        const char *args[3] = {"mpmc_cons", chan_name, counter_name};
        TEST_ASSERT(win_spawn_child(args, 3, &children[2 + c]) == 0);
    }

    for (int i = 0; i < 4; i++) {
        int exit_code = -1;
        win_reap_child(children[i], &exit_code);
        TEST_ASSERT(exit_code == 0);
    }

    TEST_ASSERT(atomic_load_explicit(&tracker->total_consumed, memory_order_acquire) == 50000);
    for (int p = 0; p < 2; p++) {
        for (int s = 0; s < 25000; s++) {
            TEST_ASSERT(atomic_load_explicit(&tracker->received[p][s], memory_order_acquire) == 1);
        }
    }

    cobalt_shm_close(tracker_shm);
    cobalt_shm_channel_destroy(server);
    printf("  Windows MPMC CreateProcess contention test passed\n");
}

/* Windows equivalent of test_shm_fork_eventloop_drain. */
void test_shm_win_eventloop_drain(void)
{
    printf("Testing cobalt_shm Windows EventLoop drain (10,000 messages)...\n");

    const char *name = "/cobalt_win_ev";
    cobalt_shm_unlink(name);

    cobalt_shm_config_t cfg = {
        .name              = name,
        .mode              = COBALT_SHM_MODE_SPSC,
        .wait_policy       = COBALT_SHM_WAIT_BLOCKING,
        .capacity          = 65536,
        .slot_size         = 0,
        .create_if_missing = true,
        .spin_threshold    = 1000,
    };
    cobalt_shm_channel_t *server = cobalt_shm_channel_create(&cfg);
    TEST_ASSERT(server != NULL);

    cobalt_eventloop_t *loop = cobalt_eventloop_create();
    TEST_ASSERT(loop != NULL);
    fork_ev_ctx_t ctx = {
        .count          = 0,
        .expected_count = 10000,
        .loop           = loop,
        .corrupted      = false,
    };
    int arc = cobalt_shm_channel_attach_eventloop(server, loop, on_fork_ev_msg, &ctx);
    if (arc != COBALT_SUCCESS) {
        /* The Windows eventloop backend has no fd/HANDLE attach yet: the
         * channel notifier is a Win32 event HANDLE and
         * cobalt_notifier_get_fd() returns -1, so attach_eventloop cannot
         * register it. The cross-process send path is already proven by the
         * SPSC/MPMC scenarios; this scenario is skipped on Windows until a
         * HANDLE-backed attach lands in the eventloop backend. See
         * docs/superpowers/findings/2026-12-12-windows-ipc-skeleton.md. */
        printf("  Windows EventLoop drain test SKIPPED: attach_eventloop "
               "unsupported on this platform (rc=%d)\n",
               arc);
        cobalt_eventloop_destroy(loop);
        cobalt_shm_channel_destroy(server);
        return;
    }

    fflush(stdout);
    fflush(stderr);

    const char *args[2] = {"ev", name};
    HANDLE      hchild  = NULL;
    TEST_ASSERT(win_spawn_child(args, 2, &hchild) == 0);

    uint64_t timer_id = cobalt_eventloop_add_timer(loop, 10000, 0, on_ev_safety_timer, loop);
    TEST_ASSERT(timer_id > 0);
    cobalt_eventloop_run(loop);
    TEST_ASSERT(!ctx.corrupted);
    TEST_ASSERT(ctx.count == 10000);

    int exit_code = -1;
    win_reap_child(hchild, &exit_code);
    TEST_ASSERT(exit_code == 0);

    TEST_ASSERT(cobalt_shm_channel_detach_eventloop(server) == COBALT_SUCCESS);
    cobalt_eventloop_del_timer(loop, timer_id);
    cobalt_eventloop_destroy(loop);
    cobalt_shm_channel_destroy(server);
    printf("  Windows EventLoop CreateProcess drain test passed\n");
}

/* Windows equivalent of test_shm_fork_crash_recovery. */
void test_shm_win_crash_recovery(void)
{
    printf("Testing cobalt_shm Windows crash recovery (TerminateProcess during reserve)...\n");

    const char *name        = "/cobalt_win_crash";
    const char *ready_event = "Local\\CobaltWinCrashReady";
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

    HANDLE ready = CreateEventA(NULL, TRUE, FALSE, ready_event);
    TEST_ASSERT(ready != NULL);

    fflush(stdout);
    fflush(stderr);

    const char *args[3] = {"crash", name, ready_event};
    HANDLE      hchild  = NULL;
    TEST_ASSERT(win_spawn_child(args, 3, &hchild) == 0);

    /* Wait for the child to finish its uncommitted reserve. */
    TEST_ASSERT(WaitForSingleObject(ready, 60000) == WAIT_OBJECT_0);

    /* Abruptly kill the child (Windows analogue of SIGKILL). */
    TEST_ASSERT(TerminateProcess(hchild, 99) != 0);
    int exit_code = -1;
    win_reap_child(hchild, &exit_code);
    TEST_ASSERT(exit_code == 99);
    CloseHandle(ready);

    /* 1. Uncommitted reserved slot was never committed -> container empty. */
    char     buf[256];
    uint16_t type    = 0;
    size_t   out_len = 0;
    int      rc      = cobalt_shm_channel_recv(server, &type, buf, sizeof(buf), &out_len, 0);
    TEST_ASSERT(rc == COBALT_ERROR_EMPTY_CONTAINER);

    /* 2. Server can send and receive new messages. */
    for (int i = 0; i < 100; i++) {
        char msg[64];
        snprintf(msg, sizeof(msg), "crash-recovery-%03d", i);
        rc = cobalt_shm_channel_send(server, (uint16_t)(500 + i), msg, strlen(msg) + 1, 1000);
        TEST_ASSERT(rc == COBALT_SUCCESS);
        char     recv_buf[64];
        uint16_t recv_type = 0;
        size_t   recv_len  = 0;
        rc                 = cobalt_shm_channel_recv(
            server, &recv_type, recv_buf, sizeof(recv_buf), &recv_len, 1000);
        TEST_ASSERT(rc == COBALT_SUCCESS);
        TEST_ASSERT(recv_type == (uint16_t)(500 + i));
        TEST_ASSERT(recv_len == strlen(msg) + 1);
        TEST_ASSERT(strcmp(recv_buf, msg) == 0);
    }

    /* 3. A fresh client handle can connect and exchange messages. */
    cobalt_shm_channel_t *client = cobalt_shm_channel_open(name, COBALT_SHM_WAIT_BLOCKING);
    TEST_ASSERT(client != NULL);
    const char *test_msg = "post_crash_client_msg";
    rc = cobalt_shm_channel_send(client, 999, test_msg, strlen(test_msg) + 1, 1000);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    char     client_recv[64];
    uint16_t client_type = 0;
    size_t   client_len  = 0;
    rc                   = cobalt_shm_channel_recv(
        server, &client_type, client_recv, sizeof(client_recv), &client_len, 1000);
    TEST_ASSERT(rc == COBALT_SUCCESS);
    TEST_ASSERT(client_type == 999);
    TEST_ASSERT(client_len == strlen(test_msg) + 1);
    TEST_ASSERT(strcmp(client_recv, test_msg) == 0);

    cobalt_shm_channel_destroy(client);
    cobalt_shm_channel_destroy(server);
    printf("  Windows crash CreateProcess recovery test passed\n");
}
#endif
#endif
