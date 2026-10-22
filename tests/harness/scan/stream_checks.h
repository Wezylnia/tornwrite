#ifndef FLASH_DURABILITY_TESTS_HARNESS_SCAN_STREAM_CHECKS_H
#define FLASH_DURABILITY_TESTS_HARNESS_SCAN_STREAM_CHECKS_H

#include <stdbool.h>
#include <stdio.h>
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

/* Reads the next line of `stream` into `line`, which holds `capacity` bytes, and returns false at
 * the end of the stream. A line that does not fit the buffer is a failure, so every line is
 * compared whole. */
static inline bool stream_next_line(FILE *stream, char *line, size_t capacity)
{
    // cppcheck-suppress ctunullpointerOutOfResources
    if (fgets(line, (int)capacity, stream) == NULL) {
        return false;
    }
    if (strchr(line, '\n') == NULL && !feof(stream)) {
        TEST_FAIL_MESSAGE("a line of the stream does not fit the line buffer");
    }
    return true;
}

/* Counts the newline characters of `stream`, which is one line per record. */
static inline unsigned long stream_count_lines(FILE *stream)
{
    unsigned long count = 0UL;
    int character = 0;
    // cppcheck-suppress nullPointerOutOfResources
    // cppcheck-suppress ctunullpointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    // cppcheck-suppress nullPointerOutOfResources
    // cppcheck-suppress ctunullpointerOutOfResources
    while ((character = fgetc(stream)) != EOF) {
        if (character == '\n') {
            ++count;
        }
    }
    return count;
}

/* Counts the lines of `stream` that begin with `prefix`. */
static inline unsigned long stream_count_lines_with_prefix(FILE *stream, const char *prefix)
{
    char line[8192];
    unsigned long count = 0UL;
    const size_t prefix_length = strlen(prefix);
    // cppcheck-suppress nullPointerOutOfResources
    // cppcheck-suppress ctunullpointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    while (stream_next_line(stream, line, sizeof(line))) {
        if (strncmp(line, prefix, prefix_length) == 0) {
            ++count;
        }
    }
    return count;
}

/* Counts the lines of `stream` that equal `expected`, newline included. */
static inline unsigned long stream_count_lines_equal(FILE *stream, const char *expected)
{
    char line[8192];
    unsigned long count = 0UL;
    // cppcheck-suppress nullPointerOutOfResources
    // cppcheck-suppress ctunullpointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    while (stream_next_line(stream, line, sizeof(line))) {
        if (strcmp(line, expected) == 0) {
            ++count;
        }
    }
    return count;
}

/* Counts the lines of `stream` whose field `name` holds `token`, the value's JSON text as the
 * record writes it: a string with its quotes, or a number or null. The value must end at a ',' or a
 * '}', so a value that starts with `token` does not match. */
static inline unsigned long stream_count_lines_with_field(FILE *stream, const char *name,
                                                          const char *token)
{
    char line[8192];
    char key[64];
    unsigned long count = 0UL;
    const size_t token_length = strlen(token);
    const int key_length = snprintf(key, sizeof(key), "\"%s\":", name);
    if (key_length < 0 || (size_t)key_length >= sizeof(key)) {
        TEST_FAIL_MESSAGE("the field name does not fit the key buffer");
    }
    // cppcheck-suppress nullPointerOutOfResources
    // cppcheck-suppress ctunullpointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    while (stream_next_line(stream, line, sizeof(line))) {
        const char *value = strstr(line, key);
        if (value == NULL) {
            continue;
        }
        value += strlen(key);
        if (strncmp(value, token, token_length) == 0 &&
            (value[token_length] == ',' || value[token_length] == '}')) {
            ++count;
        }
    }
    return count;
}

#endif
