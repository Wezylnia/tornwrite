#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "flashsim_internal.h"

/* The record schema version of docs/record-schema.md. */
#define FSIM_TRACE_PARSE_SCHEMA_VERSION 1U
/* The most negative result that a 32-bit status holds, as a magnitude. */
#define FSIM_TRACE_RESULT_MAGNITUDE_LIMIT UINT64_C(2147483648)
#define FSIM_TRACE_DECIMAL_BASE           10U

/* A position in the text of one record. */
struct fsim_trace_cursor {
    const char *text;
    size_t length;
    size_t position;
};

static void fsim_trace_skip_white_space(struct fsim_trace_cursor *cursor)
{
    while (cursor->position < cursor->length &&
           (cursor->text[cursor->position] == ' ' || cursor->text[cursor->position] == '\t' ||
            cursor->text[cursor->position] == '\r')) {
        ++cursor->position;
    }
}

/* Skips white space and takes `expected` when it is the next character. */
static bool fsim_trace_take_character(struct fsim_trace_cursor *cursor, char expected)
{
    fsim_trace_skip_white_space(cursor);
    if (cursor->position < cursor->length && cursor->text[cursor->position] == expected) {
        ++cursor->position;
        return true;
    }
    return false;
}

/* Skips white space and takes a string that holds no escape. Sets `*text_out` to the text between
 * the quotes and `*length_out` to its length. */
static bool fsim_trace_take_string(struct fsim_trace_cursor *cursor, const char **text_out,
                                   size_t *length_out)
{
    if (!fsim_trace_take_character(cursor, '"')) {
        return false;
    }
    const size_t start = cursor->position;
    while (cursor->position < cursor->length && cursor->text[cursor->position] != '"' &&
           cursor->text[cursor->position] != '\\') {
        ++cursor->position;
    }
    if (cursor->position >= cursor->length || cursor->text[cursor->position] != '"') {
        return false;
    }
    *text_out = &cursor->text[start];
    *length_out = cursor->position - start;
    ++cursor->position;
    return true;
}

/* Takes a string that equals `expected`. */
static bool fsim_trace_take_exact_string(struct fsim_trace_cursor *cursor, const char *expected)
{
    const char *text = NULL;
    size_t length = 0U;
    return fsim_trace_take_string(cursor, &text, &length) && length == strlen(expected) &&
           memcmp(text, expected, length) == 0;
}

/* Takes the key `name` and the colon after it. */
static bool fsim_trace_take_key(struct fsim_trace_cursor *cursor, const char *name)
{
    return fsim_trace_take_exact_string(cursor, name) && fsim_trace_take_character(cursor, ':');
}

/* Takes decimal digits as an unsigned integer without a leading zero before another digit or a
 * value above 64 bits. */
static bool fsim_trace_take_digits(struct fsim_trace_cursor *cursor, uint64_t *value_out)
{
    const size_t start = cursor->position;
    uint64_t value = 0U;
    while (cursor->position < cursor->length && cursor->text[cursor->position] >= '0' &&
           cursor->text[cursor->position] <= '9') {
        const uint64_t digit = (uint64_t)(cursor->text[cursor->position] - '0');
        if (value > (UINT64_MAX - digit) / FSIM_TRACE_DECIMAL_BASE) {
            return false;
        }
        value = (value * FSIM_TRACE_DECIMAL_BASE) + digit;
        ++cursor->position;
    }
    const size_t digit_count = cursor->position - start;
    if (digit_count == 0U || (digit_count > 1U && cursor->text[start] == '0')) {
        return false;
    }
    *value_out = value;
    return true;
}

/* Skips white space and takes an unsigned integer. */
static bool fsim_trace_take_unsigned(struct fsim_trace_cursor *cursor, uint64_t *value_out)
{
    fsim_trace_skip_white_space(cursor);
    return fsim_trace_take_digits(cursor, value_out);
}

/* Takes the result: an integer that is zero or negative and fits in 32 bits. */
static bool fsim_trace_take_result(struct fsim_trace_cursor *cursor, int32_t *value_out)
{
    fsim_trace_skip_white_space(cursor);
    const bool negative =
        cursor->position < cursor->length && cursor->text[cursor->position] == '-';
    uint64_t magnitude = 0U;
    if (negative) {
        ++cursor->position;
    }
    if (!fsim_trace_take_digits(cursor, &magnitude)) {
        return false;
    }
    if (!negative) {
        *value_out = 0;
        return magnitude == 0U;
    }
    if (magnitude > FSIM_TRACE_RESULT_MAGNITUDE_LIMIT) {
        return false;
    }
    *value_out = (int32_t)(-(int64_t)magnitude);
    return true;
}

static enum fsim_trace_operation fsim_trace_operation_from_text(const char *text, size_t length)
{
    static const struct {
        const char *name;
        enum fsim_trace_operation operation;
    } names[] = {{"read", FSIM_TRACE_OPERATION_READ},
                 {"program", FSIM_TRACE_OPERATION_PROGRAM},
                 {"erase", FSIM_TRACE_OPERATION_ERASE}};
    for (size_t index = 0U; index < sizeof(names) / sizeof(names[0]); ++index) {
        if (strlen(names[index].name) == length && memcmp(names[index].name, text, length) == 0) {
            return names[index].operation;
        }
    }
    return FSIM_TRACE_OPERATION_INVALID;
}

/* Takes the opening brace and the first two fields, the schema version and the record type, each
 * with the comma after it. */
static bool fsim_trace_take_header(struct fsim_trace_cursor *cursor)
{
    uint64_t schema_version = 0U;
    return fsim_trace_take_character(cursor, '{') &&
           fsim_trace_take_key(cursor, "schema_version") &&
           fsim_trace_take_unsigned(cursor, &schema_version) &&
           schema_version == FSIM_TRACE_PARSE_SCHEMA_VERSION &&
           fsim_trace_take_character(cursor, ',') && fsim_trace_take_key(cursor, "record_type") &&
           fsim_trace_take_exact_string(cursor, "flash_operation") &&
           fsim_trace_take_character(cursor, ',');
}

/* Takes the operation field and the comma after it. */
static bool fsim_trace_take_operation(struct fsim_trace_cursor *cursor,
                                      enum fsim_trace_operation *operation_out)
{
    const char *text = NULL;
    size_t length = 0U;
    if (!fsim_trace_take_key(cursor, "operation") ||
        !fsim_trace_take_string(cursor, &text, &length)) {
        return false;
    }
    *operation_out = fsim_trace_operation_from_text(text, length);
    return *operation_out != FSIM_TRACE_OPERATION_INVALID && fsim_trace_take_character(cursor, ',');
}

/* Takes the fields after the record type, up to and including the closing brace. */
static bool fsim_trace_take_fields(struct fsim_trace_cursor *cursor,
                                   struct fsim_trace_record *record)
{
    return fsim_trace_take_key(cursor, "operation_index") &&
           fsim_trace_take_unsigned(cursor, &record->operation_index) &&
           fsim_trace_take_character(cursor, ',') &&
           fsim_trace_take_operation(cursor, &record->operation) &&
           fsim_trace_take_key(cursor, "address_bytes") &&
           fsim_trace_take_unsigned(cursor, &record->address_bytes) &&
           fsim_trace_take_character(cursor, ',') && fsim_trace_take_key(cursor, "length_bytes") &&
           fsim_trace_take_unsigned(cursor, &record->length_bytes) &&
           fsim_trace_take_character(cursor, ',') && fsim_trace_take_key(cursor, "result") &&
           fsim_trace_take_result(cursor, &record->result) &&
           fsim_trace_take_character(cursor, '}');
}

enum fsim_status fsim_trace_parse_record(const char *line, size_t length,
                                         struct fsim_trace_record *record_out)
{
    struct fsim_trace_cursor cursor = {line, length, 0U};
    struct fsim_trace_record record = {0U, FSIM_TRACE_OPERATION_INVALID, 0U, 0U, 0};

    if (!fsim_trace_take_header(&cursor) || !fsim_trace_take_fields(&cursor, &record)) {
        return FSIM_STATUS_INVALID_TRACE;
    }
    fsim_trace_skip_white_space(&cursor);
    if (cursor.position != cursor.length || record.operation_index == 0U ||
        record.length_bytes == 0U) {
        return FSIM_STATUS_INVALID_TRACE;
    }
    *record_out = record;
    return FSIM_STATUS_OK;
}
