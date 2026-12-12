/*
 * fuzz_chaos.h — shared standalone driver for the Cobalt fuzz targets.
 *
 * Each tests/fuzz/fuzz_*.c file carries an LLVMFuzzerTestOneInput entry
 * point (usable verbatim with a libFuzzer/ASan build: compile with
 * -DCOBALT_FUZZ_LIBFUZZER and -fsanitize=fuzzer) and, when built
 * WITHOUT that macro, a standalone main that supports:
 *
 *   fuzz_target FILE...     run LLVMFuzzerTestOneInput on each whole file
 *   fuzz_target --chaos N  run N deterministic bit-flip mutations of the
 *                          seed corpus in tests/fuzz/seeds/<pipeline>/
 *                          (each iteration flips up to 20 random bits of a
 *                          random seed — the "20-bit" chaos mode of the
 *                          research plan; deterministic LCG so a crash is
 *                          reproducible by iteration index)
 *
 * Assertion discipline (per the plan): a valid target may reject input,
 * but it must never crash or hang. Targets abort() on real defects; the
 * chaos driver therefore counts completed iterations — a crash kills the
 * process and the last printed iteration is the repro index.
 */

#ifndef COBALT_FUZZ_CHAOS_H
#define COBALT_FUZZ_CHAOS_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dirent.h>
#endif

#define CHAOS_MAX_SEED 4096
#define CHAOS_BITFLIPS 20
#define CHAOS_MIN_SEEDS 10
#define CHAOS_LCG_SEED 0x9E3779B9u

typedef struct {
    uint32_t state;
} chaos_rng_t;

static void chaos_rng_init(chaos_rng_t *r, uint32_t seed)
{
    r->state = seed ? seed : 1u;
}

static uint32_t chaos_rng_next(chaos_rng_t *r)
{
    r->state = r->state * 1664525u + 1013904223u;
    return r->state;
}

static int chaos_load_file(const char *path, uint8_t *out, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return -1;
    }
    size_t n = fread(out, 1, cap, f);
    fclose(f);
    return (int)n;
}

#define CHAOS_MAX_PATHS 256

typedef struct {
    char paths[CHAOS_MAX_PATHS][CHAOS_MAX_SEED + 128];
    int  count;
} chaos_corpus_t;

static int chaos_load_corpus(const char *dir, chaos_corpus_t *c)
{
    c->count = 0;
#if defined(_WIN32)
    char             pattern[CHAOS_MAX_SEED + 128];
    WIN32_FIND_DATAA fd;
    HANDLE           h;
    snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && c->count < CHAOS_MAX_PATHS) {
            snprintf(c->paths[c->count], sizeof(c->paths[0]), "%s\\%s", dir, fd.cFileName);
            c->count++;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return c->count == 0 ? -1 : 0;
#else
    DIR *d = opendir(dir);
    if (d == NULL) {
        return -1;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL && c->count < CHAOS_MAX_PATHS) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
            continue;
        }
        snprintf(c->paths[c->count], sizeof(c->paths[0]), "%s/%s", dir, e->d_name);
        c->count++;
    }
    closedir(d);
    return c->count == 0 ? -1 : 0;
#endif
}

/*
 * Produce mutation `iter` of the corpus: pick a seed deterministically,
 * then flip up to CHAOS_BITFLIPS random bits. Returns the byte length of
 * the produced input (0–CHAOS_MAX_SEED).
 */
static size_t chaos_mutate(const chaos_corpus_t *c, int iter, uint8_t *out)
{
    chaos_rng_t r;
    int         n;
    chaos_rng_init(&r, CHAOS_LCG_SEED + (uint32_t)iter);
    {
        uint32_t idx = chaos_rng_next(&r) % (uint32_t)c->count;
        n            = chaos_load_file(c->paths[idx], out, CHAOS_MAX_SEED);
    }
    if (n <= 0) {
        /* unreadable or empty seed: fall back to a minimal valid probe */
        out[0] = '{';
        out[1] = '}';
        n      = 2;
    }
    for (int b = 0; b < CHAOS_BITFLIPS; b++) {
        uint32_t bit = chaos_rng_next(&r) % ((uint32_t)n * 8u);
        out[bit >> 3] ^= (uint8_t)(1u << (bit & 7u));
    }
    return (size_t)n;
}

static int
chaos_run(const char *seed_dir, int iterations, int (*run_one)(const uint8_t *data, size_t size))
{
    chaos_corpus_t c;
    if (chaos_load_corpus(seed_dir, &c) != 0) {
        fprintf(stderr, "chaos: cannot read seed corpus in %s\n", seed_dir);
        return 2;
    }
    if (c.count < CHAOS_MIN_SEEDS) {
        fprintf(
            stderr, "chaos: only %d seeds in %s, need >= %d\n", c.count, seed_dir, CHAOS_MIN_SEEDS);
        return 2;
    }
    uint8_t buf[CHAOS_MAX_SEED];
    for (int i = 0; i < iterations; i++) {
        size_t n = chaos_mutate(&c, i, buf);
        int    r = run_one(buf, n);
        if (r != 0) {
            fprintf(stderr, "chaos: discipline failure at iter %d\n", i);
            return 1;
        }
    }
    printf("chaos: %d iterations over %d seeds (%d-bit flips), 0 crashes\n",
           iterations,
           c.count,
           CHAOS_BITFLIPS);
    return 0;
}

static int chaos_run_file(int argc, char **argv, int (*run_one)(const uint8_t *data, size_t size))
{
    for (int i = 1; i < argc; i++) {
        uint8_t *buf = (uint8_t *)malloc(CHAOS_MAX_SEED * 4);
        if (buf == NULL) {
            return 2;
        }
        int n = chaos_load_file(argv[i], buf, CHAOS_MAX_SEED * 4);
        if (n < 0) {
            fprintf(stderr, "cannot read %s\n", argv[i]);
            free(buf);
            return 2;
        }
        int r = run_one(buf, (size_t)n);
        free(buf);
        if (r != 0) {
            return 1;
        }
    }
    return 0;
}

#endif /* COBALT_FUZZ_CHAOS_H */
