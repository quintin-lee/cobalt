/*
 * fuzz_regex.c — P2-A fuzz target: Pike-VM regex compiler/matcher discipline.
 *
 * Build: cmake -DCOBALT_BUILD_FUZZ=ON (opt-in research build, ASan+UBSan).
 *
 * Discipline: compile may reject a pattern, and search may return
 * 0/1/-1, but nothing may crash or hang. Input layout: the first half
 * is the pattern, the second half is the target text (each NUL-terminated
 * at its boundary). Both engines — the stack fast path and the bytecode
 * path (long patterns fall off the fast path) — are reached as the
 * mutated halves grow.
 */

#include "fuzz_chaos.h"

#include "cobalt/algorithm/regex.h"

#include <stdlib.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    size_t p_len = size / 2;
    char  *pat   = (char *)malloc(p_len + 1);
    char  *text  = (char *)malloc(size - p_len + 1);
    if (pat == NULL || text == NULL) {
        free(pat);
        free(text);
        return 0;
    }
    memcpy(pat, data, p_len);
    pat[p_len] = '\0';
    memcpy(text, data + p_len, size - p_len);
    text[size - p_len] = '\0';

    cobalt_regex_t *re = cobalt_regex_compile(pat, COBALT_REGEX_DEFAULT);
    if (re != NULL) {
        cobalt_regex_capture_t caps[COBALT_REGEX_MAX_CAPTURES];
        int                    r;
        size_t                 ncap = cobalt_regex_capture_count(re);
        if (ncap > COBALT_REGEX_MAX_CAPTURES) {
            fprintf(stderr, "regex: capture_count %zu exceeds MAX_CAPTURES\n", ncap);
            free(pat);
            free(text);
            abort();
        }
        r = cobalt_regex_search(re, text, caps, COBALT_REGEX_MAX_CAPTURES);
        if (r < -1 || r > 1) {
            fprintf(stderr, "regex: search returned %d\n", r);
            free(pat);
            free(text);
            abort();
        }
        r = cobalt_regex_match_exact(re, text, caps, COBALT_REGEX_MAX_CAPTURES);
        if (r < -1 || r > 1) {
            fprintf(stderr, "regex: match_exact returned %d\n", r);
            free(pat);
            free(text);
            abort();
        }
        cobalt_regex_destroy(re);
    }
    free(pat);
    free(text);
    return 0;
}

#ifndef COBALT_FUZZ_LIBFUZZER

static int run_one(const uint8_t *data, size_t size)
{
    return LLVMFuzzerTestOneInput(data, size);
}

int main(int argc, char **argv)
{
    if (argc >= 3 && strcmp(argv[1], "--chaos") == 0) {
        long n = strtol(argv[2], NULL, 10);
        return chaos_run("tests/fuzz/seeds/regex", (int)n, run_one);
    }
    return chaos_run_file(argc, argv, run_one);
}

#endif /* !COBALT_FUZZ_LIBFUZZER */
