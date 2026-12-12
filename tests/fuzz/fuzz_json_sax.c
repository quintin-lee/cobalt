/*
 * fuzz_json_sax.c — P2-A fuzz target: streaming SAX JSON scanner discipline.
 *
 * Build: cmake -DCOBALT_BUILD_FUZZ=ON (opt-in research build, ASan+UBSan).
 *
 * Discipline: the scanner may return any error code for any input, but
 * it must never crash or hang. Input is passed raw with an explicit
 * length, so embedded NUL bytes and truncated/oversized fragments are
 * first-class inputs (the DOM target cannot reach those through its
 * NUL-terminated API). A minimal handler exercises the unescaped-string
 * and number event paths; structural callbacks stay NULL so the
 * scanner's own validation runs unbracketed.
 */

#include "fuzz_chaos.h"

#include "cobalt/module/json_sax.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    unsigned strings;
    unsigned numbers;
} sax_ctx_t;

static bool sax_on_string(void *ctx, const char *val, size_t len)
{
    (void)val;
    (void)len;
    ((sax_ctx_t *)ctx)->strings++;
    return true;
}

static bool sax_on_number(void *ctx, double val, const char *raw, size_t raw_len)
{
    (void)val;
    (void)raw;
    (void)raw_len;
    ((sax_ctx_t *)ctx)->numbers++;
    return true;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    cobalt_json_sax_handler_t h;
    cobalt_json_error_t       err;
    sax_ctx_t                 ctx = {0, 0};
    memset(&h, 0, sizeof(h));
    h.on_string = sax_on_string;
    h.on_number = sax_on_number;
    /* a successful parse, or any error code, is a valid outcome */
    (void)cobalt_json_sax_parse((const char *)data, size, &h, &ctx, &err);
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
        return chaos_run("tests/fuzz/seeds/json_sax", (int)n, run_one);
    }
    return chaos_run_file(argc, argv, run_one);
}

#endif /* !COBALT_FUZZ_LIBFUZZER */
