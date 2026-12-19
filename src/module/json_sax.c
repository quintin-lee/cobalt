/**
 * @file json_sax.c
 * @brief High-performance streaming SAX JSON parser (structure and public API)
 */

#include "json_sax_internal.h"

/* ========================================================================= */
/* Recursive Descent Value Parser                                            */
/* ========================================================================= */

static bool parse_value(sax_parser_t *p);

static bool parse_object(sax_parser_t *p)
{
    if (p->depth >= COBALT_JSON_MAX_DEPTH) {
        return set_error(p, COBALT_JSON_ERR_DEPTH_EXCEEDED, "Exceeded maximum nesting depth (128)");
    }

    /* Consume '{' */
    p->pos++;
    p->col++;

    parser_frame_t *frame = &p->stack[p->depth++];
    frame->type           = FRAME_OBJECT;
    frame->has_items      = false;
    frame->expect_value   = false;

    if (p->handler->on_start_object) {
        if (!p->handler->on_start_object(p->ctx)) {
            p->aborted = true;
            return set_error(p, COBALT_JSON_ERR_USER_ABORTED, "User aborted in on_start_object");
        }
    }

    skip_whitespace(p);
    if (p->pos < p->len && p->str[p->pos] == '}') {
        p->pos++;
        p->col++;
        p->depth--;
        if (p->handler->on_end_object) {
            if (!p->handler->on_end_object(p->ctx)) {
                p->aborted = true;
                return set_error(p, COBALT_JSON_ERR_USER_ABORTED, "User aborted in on_end_object");
            }
        }
        return true;
    }

    while (p->pos < p->len) {
        skip_whitespace(p);
        if (p->pos >= p->len || p->str[p->pos] != '"') {
            return set_error(
                p, COBALT_JSON_ERR_UNEXPECTED_CHAR, "Expected string key in JSON object");
        }

        /* Parse Key */
        if (!cobalt_json_sax_parse_string(p, true)) {
            return false;
        }

        skip_whitespace(p);
        if (p->pos >= p->len || p->str[p->pos] != ':') {
            return set_error(p, COBALT_JSON_ERR_UNEXPECTED_CHAR, "Expected ':' after object key");
        }
        p->pos++;
        p->col++;

        /* Parse Value */
        skip_whitespace(p);
        if (!parse_value(p)) {
            return false;
        }
        frame->has_items = true;

        skip_whitespace(p);
        if (p->pos < p->len && p->str[p->pos] == ',') {
            p->pos++;
            p->col++;
            continue;
        }
        if (p->pos < p->len && p->str[p->pos] == '}') {
            p->pos++;
            p->col++;
            break;
        }

        return set_error(p, COBALT_JSON_ERR_UNEXPECTED_CHAR, "Expected ',' or '}' in JSON object");
    }

    p->depth--;
    if (p->handler->on_end_object) {
        if (!p->handler->on_end_object(p->ctx)) {
            p->aborted = true;
            return set_error(p, COBALT_JSON_ERR_USER_ABORTED, "User aborted in on_end_object");
        }
    }
    return true;
}

static bool parse_array(sax_parser_t *p)
{
    if (p->depth >= COBALT_JSON_MAX_DEPTH) {
        return set_error(p, COBALT_JSON_ERR_DEPTH_EXCEEDED, "Exceeded maximum nesting depth (128)");
    }

    /* Consume '[' */
    p->pos++;
    p->col++;

    parser_frame_t *frame = &p->stack[p->depth++];
    frame->type           = FRAME_ARRAY;
    frame->has_items      = false;
    frame->expect_value   = false;

    if (p->handler->on_start_array) {
        if (!p->handler->on_start_array(p->ctx)) {
            p->aborted = true;
            return set_error(p, COBALT_JSON_ERR_USER_ABORTED, "User aborted in on_start_array");
        }
    }

    skip_whitespace(p);
    if (p->pos < p->len && p->str[p->pos] == ']') {
        p->pos++;
        p->col++;
        p->depth--;
        if (p->handler->on_end_array) {
            if (!p->handler->on_end_array(p->ctx)) {
                p->aborted = true;
                return set_error(p, COBALT_JSON_ERR_USER_ABORTED, "User aborted in on_end_array");
            }
        }
        return true;
    }

    while (p->pos < p->len) {
        skip_whitespace(p);
        if (!parse_value(p)) {
            return false;
        }
        frame->has_items = true;

        skip_whitespace(p);
        if (p->pos < p->len && p->str[p->pos] == ',') {
            p->pos++;
            p->col++;
            continue;
        }
        if (p->pos < p->len && p->str[p->pos] == ']') {
            p->pos++;
            p->col++;
            break;
        }

        return set_error(p, COBALT_JSON_ERR_UNEXPECTED_CHAR, "Expected ',' or ']' in JSON array");
    }

    p->depth--;
    if (p->handler->on_end_array) {
        if (!p->handler->on_end_array(p->ctx)) {
            p->aborted = true;
            return set_error(p, COBALT_JSON_ERR_USER_ABORTED, "User aborted in on_end_array");
        }
    }
    return true;
}

static bool parse_value(sax_parser_t *p)
{
    skip_whitespace(p);
    if (p->pos >= p->len) {
        return set_error(p, COBALT_JSON_ERR_UNEXPECTED_EOF, "Unexpected end of input");
    }

    char c = p->str[p->pos];

    if (c == '{') {
        return parse_object(p);
    }
    if (c == '[') {
        return parse_array(p);
    }
    if (c == '"') {
        return cobalt_json_sax_parse_string(p, false);
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        return cobalt_json_sax_parse_number(p);
    }
    if (p->pos + 4 <= p->len && memcmp(p->str + p->pos, "true", 4) == 0) {
        p->pos += 4;
        p->col += 4;
        if (p->handler->on_bool) {
            if (!p->handler->on_bool(p->ctx, true)) {
                p->aborted = true;
                return set_error(p, COBALT_JSON_ERR_USER_ABORTED, "User aborted in on_bool");
            }
        }
        return true;
    }
    if (p->pos + 5 <= p->len && memcmp(p->str + p->pos, "false", 5) == 0) {
        p->pos += 5;
        p->col += 5;
        if (p->handler->on_bool) {
            if (!p->handler->on_bool(p->ctx, false)) {
                p->aborted = true;
                return set_error(p, COBALT_JSON_ERR_USER_ABORTED, "User aborted in on_bool");
            }
        }
        return true;
    }
    if (p->pos + 4 <= p->len && memcmp(p->str + p->pos, "null", 4) == 0) {
        p->pos += 4;
        p->col += 4;
        if (p->handler->on_null) {
            if (!p->handler->on_null(p->ctx)) {
                p->aborted = true;
                return set_error(p, COBALT_JSON_ERR_USER_ABORTED, "User aborted in on_null");
            }
        }
        return true;
    }

    return set_error(p, COBALT_JSON_ERR_UNEXPECTED_CHAR, "Unexpected character encountered");
}

/* ========================================================================= */
/* Public SAX API                                                            */
/* ========================================================================= */

bool cobalt_json_sax_parse(const char                      *json_str,
                           size_t                           len,
                           const cobalt_json_sax_handler_t *handler,
                           void                            *ctx,
                           cobalt_json_error_t             *err)
{
    if (err) {
        err->code       = COBALT_JSON_OK;
        err->offset     = 0;
        err->line       = 1;
        err->column     = 1;
        err->message[0] = '\0';
    }

    if (!json_str || !handler) {
        if (err) {
            err->code = COBALT_JSON_ERR_UNEXPECTED_EOF;
            snprintf(err->message, sizeof(err->message), "Invalid NULL argument");
        }
        return false;
    }

    sax_parser_t parser = {.str     = json_str,
                           .pos     = 0,
                           .len     = len,
                           .line    = 1,
                           .col     = 1,
                           .handler = handler,
                           .ctx     = ctx,
                           .err     = err,
                           .depth   = 0,
                           .aborted = false};

    skip_whitespace(&parser);
    if (parser.pos >= parser.len) {
        return set_error(&parser, COBALT_JSON_ERR_UNEXPECTED_EOF, "Empty JSON input");
    }

    if (!parse_value(&parser)) {
        return false;
    }

    skip_whitespace(&parser);
    if (parser.pos < parser.len) {
        return set_error(&parser,
                         COBALT_JSON_ERR_TRAILING_CONTENT,
                         "Unexpected trailing content after JSON root");
    }

    return true;
}
