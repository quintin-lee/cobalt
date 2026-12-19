/**
 * @file json_sax_internal.h
 * @brief Private types and scanning helpers shared by the JSON SAX parser files
 */

#ifndef COBALT_MODULE_JSON_SAX_INTERNAL_H
#define COBALT_MODULE_JSON_SAX_INTERNAL_H

#include "cobalt/module/json_sax.h"
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { FRAME_OBJECT = 0, FRAME_ARRAY = 1 } frame_type_t;

typedef struct {
    frame_type_t type;
    bool         has_items;    /**< True if at least one item has been parsed */
    bool         expect_value; /**< True if object key was parsed, expecting ':' and value */
} parser_frame_t;

typedef struct {
    const char                      *str;
    size_t                           pos;
    size_t                           len;
    size_t                           line;
    size_t                           col;
    const cobalt_json_sax_handler_t *handler;
    void                            *ctx;
    cobalt_json_error_t             *err;
    parser_frame_t                   stack[COBALT_JSON_MAX_DEPTH];
    size_t                           depth;
    bool                             aborted;
} sax_parser_t;

/* ========================================================================= */
/* SWAR Helpers                                                              */
/* ========================================================================= */

static inline uint64_t load64_le(const void *ptr)
{
    uint64_t v;
    memcpy(&v, ptr, sizeof(v));
    return v;
}

static inline uint64_t has_zero_byte(uint64_t v)
{
    return (v - 0x0101010101010101ULL) & ~v & 0x8080808080808080ULL;
}

static inline uint64_t has_byte(uint64_t v, uint8_t byte)
{
    uint64_t pattern = 0x0101010101010101ULL * byte;
    return has_zero_byte(v ^ pattern);
}

/* ========================================================================= */
/* Error Reporting                                                           */
/* ========================================================================= */

static inline bool set_error(sax_parser_t *p, cobalt_json_errcode_t code, const char *msg)
{
    if (p->err) {
        p->err->code   = code;
        p->err->offset = p->pos;
        p->err->line   = p->line;
        p->err->column = p->col;
        if (msg) {
            snprintf(p->err->message, sizeof(p->err->message), "%s", msg);
        } else {
            p->err->message[0] = '\0';
        }
    }
    return false;
}

/* ========================================================================= */
/* Whitespace Scanning                                                       */
/* ========================================================================= */

static inline void skip_whitespace(sax_parser_t *p)
{
    const char *s   = p->str;
    size_t      len = p->len;

    while (p->pos < len) {
        /* SWAR acceleration for 8 consecutive space characters (common in indentation) */
        if (p->pos + 8 <= len && load64_le(s + p->pos) == 0x2020202020202020ULL) {
            p->pos += 8;
            p->col += 8;
            continue;
        }

        char c = s[p->pos];
        if (c == ' ' || c == '\t' || c == '\r') {
            p->pos++;
            p->col++;
        } else if (c == '\n') {
            p->pos++;
            p->line++;
            p->col = 1;
        } else {
            break;
        }
    }
}

bool cobalt_json_sax_parse_string(sax_parser_t *p, bool is_key);
bool cobalt_json_sax_parse_number(sax_parser_t *p);

#endif /* COBALT_MODULE_JSON_SAX_INTERNAL_H */
