/*
 * fuzz_json_dom.c — P2-A fuzz target: JSON DOM parser round-trip discipline.
 *
 * Build: cmake -DCOBALT_BUILD_FUZZ=ON (opt-in research build, ASan+UBSan).
 *
 * Discipline (per the research plan): the parser may reject any input,
 * but it must never crash or hang. One extra assertion beyond that: a
 * DOM parse -> serialize -> re-parse -> re-serialize round trip must be
 * fixed-point (the second serialization equals the first) — any mismatch
 * means the parser/serializer disagree on canonical form.
 */

#include "fuzz_chaos.h"

#include "cobalt/module/json.h"

#include <stdlib.h>

static void dom_check(const char *text)
{
    json_node_t *root = cobalt_json_parse(text);
    if (root == NULL) {
        return; /* rejection is a valid outcome */
    }
    char *s1 = cobalt_json_serialize(root);
    cobalt_json_destroy(root);
    if (s1 == NULL) {
        return;
    }
    json_node_t *root2 = cobalt_json_parse(s1);
    if (root2 == NULL) {
        fprintf(stderr, "DOM round-trip: re-parse of own serialization failed: %s\n", s1);
        abort();
    }
    char *s2 = cobalt_json_serialize(root2);
    cobalt_json_destroy(root2);
    if (s2 == NULL || strcmp(s1, s2) != 0) {
        fprintf(stderr,
                "DOM round-trip mismatch:\n  1st: %s\n  2nd: %s\n",
                s1,
                s2 != NULL ? s2 : "(null)");
        abort();
    }
    free(s1);
    free(s2);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    /* the DOM API is NUL-terminated; embedded NULs just shorten the text */
    char *text = (char *)malloc(size + 1);
    if (text == NULL) {
        return 0;
    }
    memcpy(text, data, size);
    text[size] = '\0';
    dom_check(text);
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
        return chaos_run("tests/fuzz/seeds/json_dom", (int)n, run_one);
    }
    return chaos_run_file(argc, argv, run_one);
}

#endif /* !COBALT_FUZZ_LIBFUZZER */
