#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jsonl/jsonl.h>

#define JSONL_INITIAL_CAPACITY_BYTES  128U
#define JSONL_DIGITS_CAPACITY_BYTES   32U
#define JSONL_CONTROL_CHARACTER_LIMIT 0x20U
#define JSONL_ESCAPE_CAPACITY_BYTES   8U

struct jsonl_record {
    char *bytes;
    /* Text length without the LF that jsonl_write_line appends. */
    size_t length;
    size_t capacity;
    uint32_t depth;
    /* Bit i is set when the container at depth i + 1 is an object. */
    uint32_t object_mask;
    bool needs_separator;
    bool key_pending;
    bool has_top_level_value;
};

/* Ensures room for `additional_bytes` more text plus the LF slot. A successful call leaves
 * capacity above length, so jsonl_write_line never needs to grow the buffer. */
static JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_reserve(struct jsonl_record *record,
                                                                size_t additional_bytes)
{
    if (additional_bytes > SIZE_MAX - record->length - 1U) {
        return JSONL_STATUS_COUNTER_OVERFLOW;
    }

    const size_t required_capacity = record->length + additional_bytes + 1U;
    if (required_capacity <= record->capacity) {
        return JSONL_STATUS_OK;
    }

    size_t capacity = record->capacity == 0U ? JSONL_INITIAL_CAPACITY_BYTES : record->capacity;
    while (capacity < required_capacity) {
        if (capacity > SIZE_MAX / 2U) {
            capacity = required_capacity;
            break;
        }
        capacity *= 2U;
    }

    char *grown_bytes = realloc(record->bytes, capacity);
    if (grown_bytes == NULL) {
        return JSONL_STATUS_NO_MEMORY;
    }
    record->bytes = grown_bytes;
    record->capacity = capacity;
    return JSONL_STATUS_OK;
}

static JSONL_WARN_UNUSED_RESULT enum jsonl_status
jsonl_append(struct jsonl_record *record, const char *bytes, size_t length_bytes)
{
    const enum jsonl_status status = jsonl_reserve(record, length_bytes);
    if (status != JSONL_STATUS_OK) {
        return status;
    }
    if (length_bytes > 0U) {
        memcpy(&record->bytes[record->length], bytes, length_bytes);
        record->length += length_bytes;
    }
    return JSONL_STATUS_OK;
}

static JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_append_text(struct jsonl_record *record,
                                                                    const char *text)
{
    return jsonl_append(record, text, strlen(text));
}

/* Reports the byte length of the UTF-8 sequence that starts at `bytes`. Overlong forms,
 * surrogates, code points above U+10FFFF and truncated sequences are rejected. */
static bool jsonl_utf8_sequence_length(const unsigned char *bytes, size_t remaining_bytes,
                                       size_t *sequence_length_out)
{
    const unsigned char first = bytes[0];
    unsigned char second_minimum = 0x80U;
    unsigned char second_maximum = 0xBFU;
    size_t sequence_length = 0U;

    if (first <= 0x7FU) {
        *sequence_length_out = 1U;
        return true;
    }
    if (first >= 0xC2U && first <= 0xDFU) {
        sequence_length = 2U;
    } else if (first == 0xE0U) {
        sequence_length = 3U;
        second_minimum = 0xA0U;
    } else if ((first >= 0xE1U && first <= 0xECU) || (first >= 0xEEU && first <= 0xEFU)) {
        sequence_length = 3U;
    } else if (first == 0xEDU) {
        sequence_length = 3U;
        second_maximum = 0x9FU;
    } else if (first == 0xF0U) {
        sequence_length = 4U;
        second_minimum = 0x90U;
    } else if (first >= 0xF1U && first <= 0xF3U) {
        sequence_length = 4U;
    } else if (first == 0xF4U) {
        sequence_length = 4U;
        second_maximum = 0x8FU;
    } else {
        return false;
    }

    if (remaining_bytes < sequence_length || bytes[1] < second_minimum ||
        bytes[1] > second_maximum) {
        return false;
    }
    for (size_t index = 2U; index < sequence_length; ++index) {
        if (bytes[index] < 0x80U || bytes[index] > 0xBFU) {
            return false;
        }
    }
    *sequence_length_out = sequence_length;
    return true;
}

static bool jsonl_text_is_valid_utf8(const char *text)
{
    const unsigned char *bytes = (const unsigned char *)text;
    const size_t length_bytes = strlen(text);
    size_t offset = 0U;
    while (offset < length_bytes) {
        size_t sequence_length = 0U;
        if (!jsonl_utf8_sequence_length(&bytes[offset], length_bytes - offset, &sequence_length)) {
            return false;
        }
        offset += sequence_length;
    }
    return true;
}

static JSONL_WARN_UNUSED_RESULT enum jsonl_status
jsonl_append_escaped_character(struct jsonl_record *record, unsigned char character)
{
    switch (character) {
    case '"':
        return jsonl_append_text(record, "\\\"");
    case '\\':
        return jsonl_append_text(record, "\\\\");
    case '\b':
        return jsonl_append_text(record, "\\b");
    case '\f':
        return jsonl_append_text(record, "\\f");
    case '\n':
        return jsonl_append_text(record, "\\n");
    case '\r':
        return jsonl_append_text(record, "\\r");
    case '\t':
        return jsonl_append_text(record, "\\t");
    default:
        break;
    }

    if (character < JSONL_CONTROL_CHARACTER_LIMIT) {
        char escape[JSONL_ESCAPE_CAPACITY_BYTES];
        const int escape_length =
            snprintf(escape, sizeof(escape), "\\u%04x", (unsigned int)character);
        if (escape_length < 0) {
            return JSONL_STATUS_IO_ERROR;
        }
        return jsonl_append(record, escape, (size_t)escape_length);
    }
    const char byte = (char)character;
    return jsonl_append(record, &byte, 1U);
}

/* Appends `text` as a quoted JSON string. The caller has already validated it as UTF-8. */
static JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_append_quoted(struct jsonl_record *record,
                                                                      const char *text)
{
    enum jsonl_status status = jsonl_append_text(record, "\"");
    for (size_t index = 0U; status == JSONL_STATUS_OK && text[index] != '\0'; ++index) {
        status = jsonl_append_escaped_character(record, (unsigned char)text[index]);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_append_text(record, "\"");
    }
    return status;
}

static bool jsonl_top_container_is_object(const struct jsonl_record *record)
{
    if (record->depth == 0U) {
        return false;
    }
    return (record->object_mask & (1U << (record->depth - 1U))) != 0U;
}

/* Checks that a value may start here and writes the separator that precedes it inside an array.
 * Every failure is reported before the record changes. */
static JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_begin_value(struct jsonl_record *record)
{
    if (record->depth == 0U) {
        if (record->has_top_level_value) {
            return JSONL_STATUS_INVALID_ARGUMENT;
        }
        record->has_top_level_value = true;
        return JSONL_STATUS_OK;
    }
    if (jsonl_top_container_is_object(record)) {
        if (!record->key_pending) {
            return JSONL_STATUS_INVALID_ARGUMENT;
        }
        record->key_pending = false;
        return JSONL_STATUS_OK;
    }
    if (record->needs_separator) {
        return jsonl_append_text(record, ",");
    }
    return JSONL_STATUS_OK;
}

static JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_begin_container(struct jsonl_record *record,
                                                                        bool is_object)
{
    if (record->depth >= JSONL_MAX_DEPTH) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }
    const enum jsonl_status status = jsonl_begin_value(record);
    if (status != JSONL_STATUS_OK) {
        return status;
    }
    const enum jsonl_status append_status = jsonl_append_text(record, is_object ? "{" : "[");
    if (append_status != JSONL_STATUS_OK) {
        return append_status;
    }

    const uint32_t bit = 1U << record->depth;
    record->object_mask = is_object ? (record->object_mask | bit) : (record->object_mask & ~bit);
    record->depth += 1U;
    record->needs_separator = false;
    return JSONL_STATUS_OK;
}

static JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_end_container(struct jsonl_record *record,
                                                                      bool is_object)
{
    if (record->depth == 0U || jsonl_top_container_is_object(record) != is_object ||
        record->key_pending) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }
    const enum jsonl_status status = jsonl_append_text(record, is_object ? "}" : "]");
    if (status != JSONL_STATUS_OK) {
        return status;
    }
    record->depth -= 1U;
    record->needs_separator = true;
    return JSONL_STATUS_OK;
}

/* Writes the decimal text of a value that is already known to be placed correctly. */
static JSONL_WARN_UNUSED_RESULT enum jsonl_status
jsonl_append_digits(struct jsonl_record *record, const char *digits_text, int digit_count)
{
    if (digit_count < 0) {
        return JSONL_STATUS_IO_ERROR;
    }
    return jsonl_append(record, digits_text, (size_t)digit_count);
}

enum jsonl_status jsonl_record_create(struct jsonl_record **record_out)
{
    if (record_out == NULL) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }
    *record_out = NULL;

    struct jsonl_record *record = calloc(1U, sizeof(*record));
    if (record == NULL) {
        return JSONL_STATUS_NO_MEMORY;
    }
    *record_out = record;
    return JSONL_STATUS_OK;
}

void jsonl_record_destroy(struct jsonl_record *record)
{
    if (record == NULL) {
        return;
    }
    free(record->bytes);
    free(record);
}

enum jsonl_status jsonl_begin_object(struct jsonl_record *record)
{
    if (record == NULL) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }
    return jsonl_begin_container(record, true);
}

enum jsonl_status jsonl_end_object(struct jsonl_record *record)
{
    if (record == NULL) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }
    return jsonl_end_container(record, true);
}

enum jsonl_status jsonl_begin_array(struct jsonl_record *record)
{
    if (record == NULL) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }
    return jsonl_begin_container(record, false);
}

enum jsonl_status jsonl_end_array(struct jsonl_record *record)
{
    if (record == NULL) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }
    return jsonl_end_container(record, false);
}

enum jsonl_status jsonl_key(struct jsonl_record *record, const char *key)
{
    if (record == NULL || key == NULL || !jsonl_text_is_valid_utf8(key)) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }
    if (!jsonl_top_container_is_object(record) || record->key_pending) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }

    if (record->needs_separator) {
        const enum jsonl_status separator_status = jsonl_append_text(record, ",");
        if (separator_status != JSONL_STATUS_OK) {
            return separator_status;
        }
    }
    const enum jsonl_status quoted_status = jsonl_append_quoted(record, key);
    if (quoted_status != JSONL_STATUS_OK) {
        return quoted_status;
    }
    const enum jsonl_status colon_status = jsonl_append_text(record, ":");
    if (colon_status != JSONL_STATUS_OK) {
        return colon_status;
    }
    record->key_pending = true;
    record->needs_separator = false;
    return JSONL_STATUS_OK;
}

enum jsonl_status jsonl_add_uint(struct jsonl_record *record, uint64_t value)
{
    if (record == NULL) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }
    const enum jsonl_status status = jsonl_begin_value(record);
    if (status != JSONL_STATUS_OK) {
        return status;
    }
    char digits[JSONL_DIGITS_CAPACITY_BYTES];
    const int digit_count = snprintf(digits, sizeof(digits), "%" PRIu64, value);
    const enum jsonl_status append_status = jsonl_append_digits(record, digits, digit_count);
    if (append_status == JSONL_STATUS_OK) {
        record->needs_separator = true;
    }
    return append_status;
}

static JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_add_int(struct jsonl_record *record,
                                                                int64_t value)
{
    if (record == NULL) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }
    const enum jsonl_status status = jsonl_begin_value(record);
    if (status != JSONL_STATUS_OK) {
        return status;
    }
    char digits[JSONL_DIGITS_CAPACITY_BYTES];
    const int digit_count = snprintf(digits, sizeof(digits), "%" PRId64, value);
    const enum jsonl_status append_status = jsonl_append_digits(record, digits, digit_count);
    if (append_status == JSONL_STATUS_OK) {
        record->needs_separator = true;
    }
    return append_status;
}

static JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_add_string(struct jsonl_record *record,
                                                                   const char *value)
{
    if (record == NULL || value == NULL || !jsonl_text_is_valid_utf8(value)) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }
    const enum jsonl_status status = jsonl_begin_value(record);
    if (status != JSONL_STATUS_OK) {
        return status;
    }
    const enum jsonl_status append_status = jsonl_append_quoted(record, value);
    if (append_status == JSONL_STATUS_OK) {
        record->needs_separator = true;
    }
    return append_status;
}

/* Writes one JSON literal, such as null, true or false, as the next value. */
static JSONL_WARN_UNUSED_RESULT enum jsonl_status jsonl_add_literal(struct jsonl_record *record,
                                                                    const char *literal)
{
    if (record == NULL) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }
    const enum jsonl_status status = jsonl_begin_value(record);
    if (status != JSONL_STATUS_OK) {
        return status;
    }
    const enum jsonl_status append_status = jsonl_append_text(record, literal);
    if (append_status == JSONL_STATUS_OK) {
        record->needs_separator = true;
    }
    return append_status;
}

enum jsonl_status jsonl_put_uint(struct jsonl_record *record, const char *key, uint64_t value)
{
    const enum jsonl_status key_status = jsonl_key(record, key);
    return key_status == JSONL_STATUS_OK ? jsonl_add_uint(record, value) : key_status;
}

enum jsonl_status jsonl_put_int(struct jsonl_record *record, const char *key, int64_t value)
{
    const enum jsonl_status key_status = jsonl_key(record, key);
    return key_status == JSONL_STATUS_OK ? jsonl_add_int(record, value) : key_status;
}

enum jsonl_status jsonl_put_string(struct jsonl_record *record, const char *key, const char *value)
{
    /* The value is checked first, so a rejected member writes neither its key nor its value. */
    if (value == NULL || !jsonl_text_is_valid_utf8(value)) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }
    const enum jsonl_status key_status = jsonl_key(record, key);
    return key_status == JSONL_STATUS_OK ? jsonl_add_string(record, value) : key_status;
}

enum jsonl_status jsonl_put_null(struct jsonl_record *record, const char *key)
{
    const enum jsonl_status key_status = jsonl_key(record, key);
    return key_status == JSONL_STATUS_OK ? jsonl_add_literal(record, "null") : key_status;
}

enum jsonl_status jsonl_put_bool(struct jsonl_record *record, const char *key, bool value)
{
    const enum jsonl_status key_status = jsonl_key(record, key);
    return key_status == JSONL_STATUS_OK ? jsonl_add_literal(record, value ? "true" : "false")
                                         : key_status;
}

enum jsonl_status jsonl_write_line(struct jsonl_record *record, FILE *stream)
{
    if (record == NULL || stream == NULL || record->bytes == NULL || record->depth != 0U ||
        !record->has_top_level_value || record->key_pending) {
        return JSONL_STATUS_INVALID_ARGUMENT;
    }

    /* The LF lives in the spare capacity that every successful append keeps, so a failed write
     * leaves the record unchanged and a later write produces the same line. */
    record->bytes[record->length] = '\n';
    if (fwrite(record->bytes, 1U, record->length + 1U, stream) != record->length + 1U) {
        return JSONL_STATUS_IO_ERROR;
    }
    return JSONL_STATUS_OK;
}
