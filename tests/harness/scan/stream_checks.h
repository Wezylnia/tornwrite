#ifndef FLASH_DURABILITY_TESTS_HARNESS_SCAN_STREAM_CHECKS_H
#define FLASH_DURABILITY_TESTS_HARNESS_SCAN_STREAM_CHECKS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <unity.h>

/* Exact checks of the text that a scan writes to a stream. The streams come from tmpfile(), and
 * their callers check them for NULL, which cppcheck does not follow. */

/* Asserts that the whole stream holds `expected`, byte for byte. The stream must fit the buffer, so
 * no record can be missed by truncation. */
static inline void expect_stream_text(FILE *stream, const char *expected)
{
    static char buffer[1U << 16];
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_END));
    const long size = ftell(stream);
    if (size < 0L || (size_t)size >= sizeof(buffer)) {
        TEST_FAIL_MESSAGE("the stream does not fit the buffer");
    }
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    const size_t length = fread(buffer, 1U, (size_t)size, stream);
    TEST_ASSERT_EQUAL_UINT(length, (size_t)size);
    buffer[length] = '\0';
    TEST_ASSERT_EQUAL_STRING(expected, buffer);
}

/* Returns a NUL-terminated copy of the whole stream, of any length, which the caller frees. */
static inline char *stream_copy(FILE *stream)
{
    char *text = NULL;
    size_t length = 0U;
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_END));
    const long size = ftell(stream);
    if (size < 0L) {
        TEST_FAIL_MESSAGE("the stream has no length");
    }
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    text = malloc((size_t)size + 1U);
    if (text == NULL) {
        TEST_FAIL_MESSAGE("the stream copy cannot be allocated");
    }
    length = fread(text, 1U, (size_t)size, stream);
    TEST_ASSERT_EQUAL_UINT(length, (size_t)size);
    text[length] = '\0';
    return text;
}

/* Returns the length of the line that starts at `line`, newline included. A last line without a
 * newline is measured to the end of the text. */
static inline size_t stream_line_length(const char *line)
{
    const char *end = strchr(line, '\n');
    return end == NULL ? strlen(line) : (size_t)(end - line) + 1U;
}

/* Returns the first occurrence of `key` that lies within the first `length` bytes of `line`, or
 * NULL when there is none. */
static inline const char *stream_find_in_line(const char *line, size_t length, const char *key)
{
    const size_t key_length = strlen(key);
    for (size_t offset = 0U; offset + key_length <= length; ++offset) {
        if (strncmp(line + offset, key, key_length) == 0) {
            return line + offset;
        }
    }
    return NULL;
}

/* Counts the newline characters of `stream`, which is one line per record. */
static inline unsigned long stream_count_lines(FILE *stream)
{
    char *text = stream_copy(stream);
    unsigned long count = 0UL;
    const char *newline = strchr(text, '\n');
    while (newline != NULL) {
        ++count;
        newline = strchr(newline + 1, '\n');
    }
    free(text);
    return count;
}

/* Counts the lines of `stream` that begin with `prefix`. */
static inline unsigned long stream_count_lines_with_prefix(FILE *stream, const char *prefix)
{
    char *text = stream_copy(stream);
    const size_t prefix_length = strlen(prefix);
    unsigned long count = 0UL;
    const char *line = text;
    while (*line != '\0') {
        if (strncmp(line, prefix, prefix_length) == 0) {
            ++count;
        }
        line += stream_line_length(line);
    }
    free(text);
    return count;
}

/* Counts the lines of `stream` that equal `expected`, newline included. */
static inline unsigned long stream_count_lines_equal(FILE *stream, const char *expected)
{
    char *text = stream_copy(stream);
    const size_t expected_length = strlen(expected);
    unsigned long count = 0UL;
    const char *line = text;
    while (*line != '\0') {
        const size_t length = stream_line_length(line);
        if (length == expected_length && strncmp(line, expected, length) == 0) {
            ++count;
        }
        line += length;
    }
    free(text);
    return count;
}

/* Counts the lines of `stream` whose field `name` holds `token`, the value's JSON text as the
 * record writes it: a string with its quotes, or a number or null. The value must end at a ',' or a
 * '}', so a value that starts with `token` does not match. */
static inline unsigned long stream_count_lines_with_field(FILE *stream, const char *name,
                                                          const char *token)
{
    char key[64];
    const int key_length = snprintf(key, sizeof(key), "\"%s\":", name);
    if (key_length < 0 || (size_t)key_length >= sizeof(key)) {
        TEST_FAIL_MESSAGE("the field name does not fit the key buffer");
    }
    char *text = stream_copy(stream);
    const size_t token_length = strlen(token);
    unsigned long count = 0UL;
    const char *line = text;
    while (*line != '\0') {
        const size_t length = stream_line_length(line);
        const char *value = stream_find_in_line(line, length, key);
        if (value != NULL) {
            value += key_length;
            if (strncmp(value, token, token_length) == 0 &&
                (value[token_length] == ',' || value[token_length] == '}')) {
                ++count;
            }
        }
        line += length;
    }
    free(text);
    return count;
}

#endif
