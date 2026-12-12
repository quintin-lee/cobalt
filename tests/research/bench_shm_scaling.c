/* bench_shm_scaling.c — POC-A1 shared-memory channel scaling harness.
 *
 * Out-of-circuit research binary (built only with -DCOBALT_BUILD_RESEARCH=ON,
 * NOT registered in ctest/CI). Measures cobalt_shm_channel_t MPMC latency
 * degradation as producer/consumer thread counts scale, with an SPSC
 * control as the latency lower bound.
 *
 * Method:
 *   - MPMC cells: P producers + P consumers (P in {2,4,8,16}), 200,000
 *     messages per cell (iteration-driven: each producer sends total/P).
 *   - SPSC control: 1 producer + 1 consumer, same total and payloads.
 *   - Payloads: 64 B, 1024 B, 65536 B.
 *   - Latency: producer embeds a CLOCK_MONOTONIC timestamp in the first 8
 *     bytes of each message; consumer computes now - ts on receive.
 *     Recorded per consumer, merged and sorted for P50/P99/P999.
 *   - Integrity: CRC32 over the payload body (bytes [16..len)); any
 *     mismatch is counted as a data error (would indicate a broken ring).
 *   - All cells use COBALT_SHM_WAIT_SPIN: non-blocking poll +
 *     cobalt_thread_yield(), so the measured interval is the ring data
 *     path only. Each latency sample additionally carries one clock_gettime()
 *     call on each side (roughly 20-40 ns on this host class); the SPSC
 *     control shares the same overhead, so relative degradation is the
 *     signal of interest (gate G1: P99(16 threads) / P99(2 threads)).
 *
 * Usage:
 *   bench_shm_scaling [--selftest] [--json [DIR]] [--payloads 64,1024,65536]
 *   --selftest        SPSC 1P+1C, 10,000 msgs: CRC + per-seq loss/dup check.
 *   --json [DIR]      also emit DIR/bench_shm_scaling.json (default DIR:
 *                     tests/research/results, relative to CWD).
 */
#include "cobalt/module/shm_channel.h"
#include "cobalt/platform/shm.h"
#include "cobalt/platform/thread.h"
#include "cobalt/runtime/error.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef _WIN32
#include <unistd.h>
#endif

#ifdef _WIN32
#include <direct.h>
#define BENCH_MKDIR(d) _mkdir((d))
#else
#include <sys/stat.h>
#define BENCH_MKDIR(d) mkdir((d), 0755)
#endif

#define BENCH_TOTAL_MSGS 200000u
#define BENCH_NPAYLOADS 3
#define BENCH_NSTEPS 4
#define BENCH_MPMC_SLOTS 1024u
#define BENCH_SEND_TIMEOUT_MS 5000
#define BENCH_MAX_THREADS 32
#define SELFTEST_TOTAL_MSGS 10000u

static const uint32_t g_default_payloads[BENCH_NPAYLOADS] = {64u, 1024u, 65536u};
static const int      g_thread_steps[BENCH_NSTEPS]        = {2, 4, 8, 16};

typedef struct {
    char     mode[8];
    int      producers;
    int      consumers;
    uint32_t payload_bytes;
    uint64_t total_msgs;
    double   wall_s;
    double   ops_per_s;
    uint64_t p50_ns;
    uint64_t p99_ns;
    uint64_t p999_ns;
    uint32_t crc_errors;
    uint32_t send_failures;
    uint32_t recv_failures;
    int      valid;
} cell_result_t;

/* ------------------------------------------------------------------ */
/* globals shared with worker threads (single-threaded between cells)  */
/* ------------------------------------------------------------------ */

static atomic_uint   g_start;
static atomic_uint   g_ready;
static atomic_uint   g_abort;
static atomic_uint   g_producers_done;
static atomic_ullong g_received;
static atomic_uint   g_crc_errors;
static atomic_uint   g_send_failures;
static atomic_uint   g_recv_failures;
static atomic_uint   g_open_failures;

static uint64_t bench_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int bench_cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a;
    uint64_t y = *(const uint64_t *)b;
    return (x < y) ? -1 : (x > y) ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* CRC32 (IEEE, reflected) — same algorithm as tests/unit/test_shm.c  */
/* ------------------------------------------------------------------ */

static uint32_t g_crc32_table[256];

static void crc32_init(void)
{
    unsigned i, k;
    uint32_t c;
    for (i = 0; i < 256u; i++) {
        c = i;
        for (k = 0; k < 8u; k++) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        g_crc32_table[i] = c;
    }
}

static uint32_t crc32_buf(const uint8_t *buf, size_t len)
{
    uint32_t c = 0xFFFFFFFFu;
    size_t   i;
    for (i = 0; i < len; i++) {
        c = g_crc32_table[(c ^ buf[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

static uint8_t filler_byte(uint32_t seq, uint32_t off)
{
    return (uint8_t)((seq * 31u + off * 7u) & 0xFFu);
}

/* ------------------------------------------------------------------ */
/* worker threads                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    char                 *name;
    uint32_t              payload;
    uint32_t              seq_base;
    uint32_t              per_producer;
    uint64_t              total;
    uint8_t              *msg;
    uint8_t              *recv_buf;
    uint64_t             *lats;
    uint64_t              lat_count;
    uint8_t              *seen;
    int                   seen_check;
    cobalt_shm_channel_t *ch;
} worker_arg_t;

static void *producer_main(void *opaque)
{
    worker_arg_t         *arg = (worker_arg_t *)opaque;
    cobalt_shm_channel_t *ch  = cobalt_shm_channel_open(arg->name, COBALT_SHM_WAIT_SPIN);
    if (ch != NULL) {
        arg->ch = ch;
    } else {
        atomic_fetch_add_explicit(&g_open_failures, 1, memory_order_relaxed);
    }
    atomic_fetch_add_explicit(&g_ready, 1, memory_order_release);

    if (ch == NULL) {
        return (void *)0;
    }

    while (atomic_load_explicit(&g_start, memory_order_acquire) == 0 &&
           atomic_load_explicit(&g_abort, memory_order_acquire) == 0) {
        cobalt_thread_yield();
    }
    if (atomic_load_explicit(&g_abort, memory_order_relaxed) != 0) {
        return (void *)0;
    }

    uint32_t i;
    for (i = 0; i < arg->per_producer; i++) {
        uint32_t seq = arg->seq_base + i;
        uint64_t ts  = bench_now_ns();
        memcpy(arg->msg, &ts, sizeof(ts));
        /* seq is outside the CRC region ([16..)); filler/crc stay prebuilt */
        memcpy(arg->msg + 8, &seq, sizeof(seq));
        int rc = cobalt_shm_channel_send(ch, 1, arg->msg, arg->payload, BENCH_SEND_TIMEOUT_MS);
        if (rc != COBALT_SUCCESS) {
            atomic_fetch_add_explicit(&g_send_failures, 1, memory_order_relaxed);
            break;
        }
    }
    atomic_fetch_add_explicit(&g_producers_done, 1, memory_order_release);
    return (void *)0;
}

static void *consumer_main(void *opaque)
{
    worker_arg_t         *arg = (worker_arg_t *)opaque;
    cobalt_shm_channel_t *ch  = cobalt_shm_channel_open(arg->name, COBALT_SHM_WAIT_SPIN);
    if (ch != NULL) {
        arg->ch = ch;
    } else {
        atomic_fetch_add_explicit(&g_open_failures, 1, memory_order_relaxed);
    }
    atomic_fetch_add_explicit(&g_ready, 1, memory_order_release);

    if (ch == NULL) {
        return (void *)0;
    }

    while (atomic_load_explicit(&g_start, memory_order_acquire) == 0 &&
           atomic_load_explicit(&g_abort, memory_order_acquire) == 0) {
        cobalt_thread_yield();
    }
    if (atomic_load_explicit(&g_abort, memory_order_relaxed) != 0) {
        return (void *)0;
    }

    uint16_t type = 0;
    for (;;) {
        uint64_t got = atomic_load_explicit(&g_received, memory_order_relaxed);
        if (got >= arg->total || atomic_load_explicit(&g_abort, memory_order_acquire) != 0) {
            break;
        }
        size_t out_len = 0;
        int    rc =
            cobalt_shm_channel_recv(ch, &type, arg->recv_buf, (size_t)arg->payload, &out_len, 0);
        if (rc != COBALT_SUCCESS) {
            if (rc == COBALT_ERROR_EMPTY_CONTAINER) {
                cobalt_thread_yield();
                continue;
            }
            atomic_fetch_add_explicit(&g_recv_failures, 1, memory_order_relaxed);
            break;
        }
        if (out_len < 16u) {
            atomic_fetch_add_explicit(&g_crc_errors, 1, memory_order_relaxed);
            atomic_fetch_add_explicit(&g_received, 1, memory_order_relaxed);
            continue;
        }
        uint64_t ts = 0;
        memcpy(&ts, arg->recv_buf, sizeof(ts));
        uint64_t now        = bench_now_ns();
        uint32_t stored_crc = 0;
        memcpy(&stored_crc, arg->recv_buf + 12, sizeof(stored_crc));
        uint32_t actual_crc = crc32_buf(arg->recv_buf + 16, (size_t)out_len - 16u);
        if (stored_crc != actual_crc) {
            atomic_fetch_add_explicit(&g_crc_errors, 1, memory_order_relaxed);
        }
        uint32_t seq = 0;
        memcpy(&seq, arg->recv_buf + 8, sizeof(seq));
        if (arg->seen_check && arg->seen != NULL && seq < arg->total) {
            if (arg->seen[seq] != 0) {
                /* duplicate delivery would be a ring violation */
                atomic_fetch_add_explicit(&g_crc_errors, 1, memory_order_relaxed);
            }
            arg->seen[seq] = 1;
        }
        arg->lats[arg->lat_count++] = (now > ts) ? (now - ts) : 0;
        atomic_fetch_add_explicit(&g_received, 1, memory_order_relaxed);
    }
    return (void *)0;
}

/* ------------------------------------------------------------------ */
/* cell driver                                                         */
/* ------------------------------------------------------------------ */

static void build_producer_msg(uint8_t *msg, uint32_t payload, uint32_t seq)
{
    memset(msg, 0, 16);
    memcpy(msg + 8, &seq, sizeof(seq));
    uint32_t off;
    for (off = 16u; off < payload; off++) {
        msg[off] = filler_byte(seq, off);
    }
    uint32_t crc = crc32_buf(msg + 16, (size_t)payload - 16u);
    memcpy(msg + 12, &crc, sizeof(crc));
}

static void cleanup_cell(const char *name)
{
    if (name == NULL) {
        return;
    }
    cobalt_shm_unlink(name);
#ifndef _WIN32
    {
        char        path[256];
        const char *p = name;
        while (*p == '/') {
            p++;
        }
        snprintf(path, sizeof(path), "/dev/shm/%s_notif", p);
        unlink(path);
        snprintf(path, sizeof(path), "/tmp/%s_notif", p);
        unlink(path);
    }
#endif
}

/*
 * Run one cell: `producers` producers, `consumers` consumers sharing one
 * channel, `payload`-byte messages, `total` messages overall.
 * seen_check: per-seq loss/dup verification (selftest only).
 */
static void run_cell(cell_result_t *out,
                     int            is_spsc,
                     int            producers,
                     int            consumers,
                     uint32_t       payload,
                     uint64_t       total,
                     int            seen_check)
{
    memset(out, 0, sizeof(*out));
    out->producers     = producers;
    out->consumers     = consumers;
    out->payload_bytes = payload;
    out->total_msgs    = total;
    snprintf(out->mode, sizeof(out->mode), "%s", is_spsc ? "spsc" : "mpmc");

    char name[64];
    snprintf(name, sizeof(name), "benchshm_%s_%u_%d", out->mode, payload, (int)producers);
    cleanup_cell(name);

    cobalt_shm_config_t cfg = {
        .name              = name,
        .mode              = is_spsc ? COBALT_SHM_MODE_SPSC : COBALT_SHM_MODE_MPMC,
        .wait_policy       = COBALT_SHM_WAIT_SPIN,
        .capacity          = is_spsc ? (size_t)payload * 1024u : (size_t)BENCH_MPMC_SLOTS,
        .slot_size         = is_spsc ? 0 : (size_t)payload,
        .create_if_missing = true,
        .spin_threshold    = 1000,
    };
    cobalt_shm_channel_t *server = cobalt_shm_channel_create(&cfg);
    if (server == NULL) {
        out->valid = 0;
        fprintf(stderr,
                "  [cell %s p=%d c=%d payload=%u] channel create failed\n",
                out->mode,
                producers,
                consumers,
                payload);
        return;
    }

    /* reset per-cell shared state */
    atomic_store_explicit(&g_start, 0, memory_order_relaxed);
    atomic_store_explicit(&g_ready, 0, memory_order_relaxed);
    atomic_store_explicit(&g_abort, 0, memory_order_relaxed);
    atomic_store_explicit(&g_producers_done, 0, memory_order_relaxed);
    atomic_store_explicit(&g_received, 0, memory_order_relaxed);
    atomic_store_explicit(&g_crc_errors, 0, memory_order_relaxed);
    atomic_store_explicit(&g_send_failures, 0, memory_order_relaxed);
    atomic_store_explicit(&g_recv_failures, 0, memory_order_relaxed);
    atomic_store_explicit(&g_open_failures, 0, memory_order_relaxed);

    int           nthreads     = producers + consumers;
    uint32_t      per_producer = (uint32_t)(total / (uint64_t)producers);
    worker_arg_t *args         = (worker_arg_t *)calloc((size_t)nthreads, sizeof(worker_arg_t));
    int           i;
    if (args == NULL) {
        out->valid = 0;
        fprintf(stderr, "  [cell] arg allocation failure\n");
        cobalt_shm_channel_destroy(server);
        cleanup_cell(name);
        return;
    }
    for (i = 0; i < nthreads; i++) {
        args[i].name       = name;
        args[i].payload    = payload;
        args[i].total      = total;
        args[i].seen_check = seen_check;
        if (i < producers) {
            args[i].seq_base     = (uint32_t)i * per_producer;
            args[i].per_producer = per_producer;
            args[i].msg          = (uint8_t *)malloc((size_t)payload);
            if (args[i].msg == NULL) {
                out->valid = 0;
                fprintf(stderr, "  [cell] producer msg allocation failure\n");
                goto cleanup;
            }
            build_producer_msg(args[i].msg, payload, args[i].seq_base);
        } else {
            args[i].recv_buf = (uint8_t *)malloc((size_t)payload);
            args[i].lats     = (uint64_t *)malloc((size_t)total * sizeof(uint64_t));
            args[i].seen     = seen_check ? (uint8_t *)calloc(total, 1) : NULL;
            if (args[i].recv_buf == NULL || args[i].lats == NULL ||
                (seen_check && args[i].seen == NULL)) {
                out->valid = 0;
                fprintf(stderr, "  [cell] consumer allocation failure\n");
                goto cleanup;
            }
        }
    }

    cobalt_thread_t ths[BENCH_MAX_THREADS];
    memset(ths, 0, sizeof(ths));
    int ok = 1;
    for (i = 0; i < producers; i++) {
        if (cobalt_thread_create(producer_main, &args[i], &ths[i]) != 0) {
            ok = 0;
            break;
        }
    }
    for (i = 0; i < consumers; i++) {
        if (cobalt_thread_create(consumer_main, &args[producers + i], &ths[producers + i]) != 0) {
            ok = 0;
            break;
        }
    }

    double t0 = 0.0;
    double t1 = 0.0;
    if (ok) {
        /* barrier: wait until every worker attached (or failed attach),
         * then release the send loop */
        uint64_t t_wait = bench_now_ns();
        while (atomic_load_explicit(&g_ready, memory_order_acquire) < (unsigned)nthreads &&
               bench_now_ns() - t_wait < 10000000000ull) {
            cobalt_thread_yield();
        }
        t0 = (double)bench_now_ns() / 1e9;
        atomic_store_explicit(&g_start, 1, memory_order_release);
    } else {
        /* thread create failed: unblock any workers that did start */
        atomic_store_explicit(&g_abort, 1, memory_order_release);
        atomic_store_explicit(&g_start, 1, memory_order_release);
    }

    for (i = 0; i < nthreads; i++) {
        if (ths[i] != NULL) {
            cobalt_thread_join(ths[i]);
        }
    }
    t1          = (double)bench_now_ns() / 1e9;
    out->wall_s = ok ? (t1 - t0) : 0.0;

    out->crc_errors    = atomic_load_explicit(&g_crc_errors, memory_order_relaxed);
    out->send_failures = atomic_load_explicit(&g_send_failures, memory_order_relaxed);
    out->recv_failures = atomic_load_explicit(&g_recv_failures, memory_order_relaxed);
    out->valid         = ok && (out->crc_errors == 0) && (out->send_failures == 0) &&
                 (out->recv_failures == 0) &&
                 (atomic_load_explicit(&g_open_failures, memory_order_relaxed) == 0) &&
                 (atomic_load_explicit(&g_received, memory_order_relaxed) == total);

    /* merge + sort latencies across consumers */
    {
        uint64_t n = 0;
        for (i = 0; i < consumers; i++) {
            n += args[producers + i].lat_count;
        }
        if (n > 0) {
            uint64_t *all = (uint64_t *)malloc((size_t)n * sizeof(uint64_t));
            uint64_t  p   = 0;
            for (i = 0; i < consumers; i++) {
                uint64_t cnt = args[producers + i].lat_count;
                memcpy(all + p, args[producers + i].lats, (size_t)cnt * sizeof(uint64_t));
                p += cnt;
            }
            qsort(all, (size_t)n, sizeof(uint64_t), bench_cmp_u64);
            out->p50_ns  = all[(n * 50u) / 100u];
            out->p99_ns  = all[(n * 99u) / 100u];
            out->p999_ns = all[n >= 1000u ? (n * 999u) / 1000u : n - 1u];
            free(all);
        }
        out->ops_per_s = out->wall_s > 0.0 ? (double)total / out->wall_s : 0.0;
    }

    printf("  [%-4s p=%2d c=%2d payload=%6u] %8llu msgs, wall %7.4f s, %14.0f ops/s, "
           "p50 %6llu ns, p99 %8llu ns, p999 %8llu ns%s\n",
           out->mode,
           producers,
           consumers,
           payload,
           (unsigned long long)total,
           out->wall_s,
           out->ops_per_s,
           (unsigned long long)out->p50_ns,
           (unsigned long long)out->p99_ns,
           (unsigned long long)out->p999_ns,
           out->valid ? "" : "  [INVALID]");

cleanup:
    for (i = 0; i < nthreads; i++) {
        worker_arg_t *a = &args[i];
        if (a->ch != NULL) {
            cobalt_shm_channel_destroy(a->ch);
            a->ch = NULL;
        }
        free(a->msg);
        free(a->recv_buf);
        free(a->lats);
        free(a->seen);
    }
    free(args);
    cobalt_shm_channel_destroy(server);
    cleanup_cell(name);
}

/* ------------------------------------------------------------------ */
/* selftest: SPSC 1P+1C, per-seq loss/dup + CRC                        */
/* ------------------------------------------------------------------ */

static int run_selftest(void)
{
    crc32_init();
    cell_result_t r;
    printf("selftest: SPSC 1P+1C, %u msgs, 64 B payloads (loss/dup + CRC check)\n",
           SELFTEST_TOTAL_MSGS);
    run_cell(&r, 1, 1, 1, 64u, SELFTEST_TOTAL_MSGS, 1);
    if (!r.valid) {
        printf("selftest FAILED: crc=%u send_fail=%u recv_fail=%u received=%llu/%llu\n",
               r.crc_errors,
               r.send_failures,
               r.recv_failures,
               (unsigned long long)atomic_load_explicit(&g_received, memory_order_relaxed),
               (unsigned long long)SELFTEST_TOTAL_MSGS);
        return 1;
    }
    printf("selftest OK (%llu msgs, p99 %llu ns)\n",
           (unsigned long long)SELFTEST_TOTAL_MSGS,
           (unsigned long long)r.p99_ns);
    return 0;
}

/* ------------------------------------------------------------------ */
/* json output                                                         */
/* ------------------------------------------------------------------ */

static int
write_json(const cell_result_t *cells, int ncells, const char *dir, const char *json_path)
{
    FILE *f;
    int   i;
    BENCH_MKDIR(dir);
    f = fopen(json_path, "w");
    if (f == NULL) {
        fprintf(stderr, "cannot open %s for writing\n", json_path);
        return 1;
    }
    fprintf(f,
            "{\n"
            "  \"harness\": \"bench_shm_scaling\",\n"
            "  \"total_msgs_per_cell\": %u,\n"
            "  \"wait_policy\": \"SPIN\",\n"
            "  \"cells\": [\n",
            BENCH_TOTAL_MSGS);
    for (i = 0; i < ncells; i++) {
        const cell_result_t *c = &cells[i];
        fprintf(f,
                "    { \"mode\": \"%s\", \"producers\": %d, \"consumers\": %d, "
                "\"payload_bytes\": %u, \"total_msgs\": %llu, \"wall_s\": %.6f, "
                "\"ops_per_s\": %.1f, \"p50_ns\": %llu, \"p99_ns\": %llu, "
                "\"p999_ns\": %llu, \"crc_errors\": %u, \"send_failures\": %u, "
                "\"recv_failures\": %u, \"valid\": %s }%s\n",
                c->mode,
                c->producers,
                c->consumers,
                c->payload_bytes,
                (unsigned long long)c->total_msgs,
                c->wall_s,
                c->ops_per_s,
                (unsigned long long)c->p50_ns,
                (unsigned long long)c->p99_ns,
                (unsigned long long)c->p999_ns,
                c->crc_errors,
                c->send_failures,
                c->recv_failures,
                c->valid ? "true" : "false",
                (i + 1 < ncells) ? "," : "");
    }
    fprintf(f, "  ]\n}\n");
    fclose(f);
    printf("json written: %s\n", json_path);
    return 0;
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv)
{
    int         do_selftest = 0;
    int         do_json     = 0;
    const char *json_dir    = "tests/research/results";
    int         i, j;
    int         npayloads = 0;
    uint32_t    payloads[BENCH_NPAYLOADS];

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selftest") == 0) {
            do_selftest = 1;
        } else if (strcmp(argv[i], "--json") == 0) {
            do_json = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                i++;
                json_dir = argv[i];
            }
        } else if (strcmp(argv[i], "--payloads") == 0) {
            if (i + 1 < argc) {
                char *tmp = (char *)malloc(strlen(argv[i + 1]) + 1);
                char *tok;
                if (tmp != NULL) {
                    strcpy(tmp, argv[i + 1]);
                    tok = strtok(tmp, ",");
                    while (tok != NULL && npayloads < BENCH_NPAYLOADS) {
                        payloads[npayloads++] = (uint32_t)strtoul(tok, NULL, 10);
                        tok                   = strtok(NULL, ",");
                    }
                    free(tmp);
                }
                i++;
            }
        }
    }

    if (do_selftest) {
        return run_selftest();
    }

    crc32_init();
    if (npayloads == 0) {
        memcpy(payloads, g_default_payloads, BENCH_NPAYLOADS * sizeof(uint32_t));
        npayloads = BENCH_NPAYLOADS;
    }

    cell_result_t cells[BENCH_NPAYLOADS * (1 + BENCH_NSTEPS)];
    int           ncells = 0;
#ifndef _WIN32
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    printf("bench_shm_scaling: %ld CPUs visible, %d payloads, %u msgs/cell, MPMC slots=%u\n",
           ncpu,
           npayloads,
           BENCH_TOTAL_MSGS,
           BENCH_MPMC_SLOTS);
#else
    printf("bench_shm_scaling: %d payloads, %u msgs/cell, MPMC slots=%u\n",
           npayloads,
           BENCH_TOTAL_MSGS,
           BENCH_MPMC_SLOTS);
#endif
    printf("  wait policy: SPIN (non-blocking poll + yield); each latency sample carries one\n"
           "  clock_gettime() per side; relative degradation is the signal (gate G1).\n");

    for (j = 0; j < npayloads; j++) {
        uint32_t pl = payloads[j];
        if (pl < 64u || pl > 1048576u) {
            fprintf(stderr, "payload %u out of range [64..1048576]\n", pl);
            return 1;
        }
        run_cell(&cells[ncells++], 1, 1, 1, pl, BENCH_TOTAL_MSGS, 0);
        for (i = 0; i < BENCH_NSTEPS; i++) {
            run_cell(
                &cells[ncells++], 0, g_thread_steps[i], g_thread_steps[i], pl, BENCH_TOTAL_MSGS, 0);
        }
    }

    /* gate G1: P99(16 threads) / P99(2 threads) per payload */
    printf("\nGate G1 — P99(16T) / P99(2T) per payload (trigger MPMC spec if > 5.0):\n");
    for (j = 0; j < npayloads; j++) {
        const cell_result_t *m2  = &cells[j * 5 + 1];
        const cell_result_t *m16 = &cells[j * 5 + 4];
        if (m2->valid && m16->valid && m2->p99_ns > 0) {
            double ratio = (double)m16->p99_ns / (double)m2->p99_ns;
            printf("  payload %6u: p99(2T)=%8llu ns, p99(16T)=%8llu ns, ratio=%.2f %s\n",
                   payloads[j],
                   (unsigned long long)m2->p99_ns,
                   (unsigned long long)m16->p99_ns,
                   ratio,
                   ratio > 5.0 ? "TRIGGER" : "ok");
        } else {
            printf("  payload %6u: INVALID cells, G1 indeterminate\n", payloads[j]);
        }
    }

    if (do_json) {
        char path[512];
        snprintf(path, sizeof(path), "%s/bench_shm_scaling.json", json_dir);
        write_json(cells, ncells, json_dir, path);
    }
    return 0;
}
