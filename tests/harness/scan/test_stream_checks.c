#include <stdio.h>

#include <unity.h>

#include "stream_checks.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* Returns a stream that holds `text` from its start. The caller closes it. */
static FILE *stream_holding(const char *text)
{
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    // cppcheck-suppress nullPointerOutOfResources
    if (fputs(text, stream) == EOF) {
        TEST_FAIL_MESSAGE("the test stream cannot be written");
    }
    return stream;
}

/* Counts the string values of the field "violation_rule" that equal cut_partial_value. A value that
 * only starts with it, a null value and a line without the field do not count. */
static void test_field_count_matches_a_whole_string_value(void)
{
    FILE *stream = stream_holding("{\"a\":1,\"violation_rule\":\"cut_partial_value\",\"b\":2}\n"
                                  "{\"violation_rule\":\"cut_partial_value_x\"}\n"
                                  "{\"violation_rule\":null}\n"
                                  "{\"violation_rule\":\"cut_partial_value\"}\n"
                                  "{\"other\":\"violation_rule\"}\n");

    TEST_ASSERT_EQUAL_UINT64(
        2U, stream_count_lines_with_field(stream, "violation_rule", "\"cut_partial_value\""));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A number matches only when its whole text is the value: the token 12 does not match 120 or 1. */
static void test_field_count_matches_a_whole_number(void)
{
    FILE *stream = stream_holding("{\"cut_operation_index\":12,\"x\":1}\n"
                                  "{\"cut_operation_index\":120}\n"
                                  "{\"cut_operation_index\":1}\n"
                                  "{\"cut_operation_index\":12}\n");

    TEST_ASSERT_EQUAL_UINT64(2U,
                             stream_count_lines_with_field(stream, "cut_operation_index", "12"));
    TEST_ASSERT_EQUAL_UINT64(1U, stream_count_lines_with_field(stream, "cut_operation_index", "1"));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A null value matches the token null, and a string that spells null does not. */
static void test_field_count_matches_null_and_not_the_string_null(void)
{
    FILE *stream = stream_holding("{\"violation_rule\":null,\"x\":1}\n"
                                  "{\"violation_rule\":\"null\"}\n"
                                  "{\"violation_rule\":null}\n");

    TEST_ASSERT_EQUAL_UINT64(2U, stream_count_lines_with_field(stream, "violation_rule", "null"));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A line equals the expected text only when the newline is part of both. */
static void test_line_count_equal_compares_whole_lines(void)
{
    FILE *stream = stream_holding("abc\nabcd\nabc\nxabc\n");

    TEST_ASSERT_EQUAL_UINT64(2U, stream_count_lines_equal(stream, "abc\n"));
    TEST_ASSERT_EQUAL_UINT64(0U, stream_count_lines_equal(stream, "abc"));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Counts the lines that begin with the prefix, and no line that only contains it. */
static void test_line_count_with_prefix_counts_lines_that_begin_with_it(void)
{
    FILE *stream = stream_holding("scan one\nscan two\nother scan\n");

    TEST_ASSERT_EQUAL_UINT64(2U, stream_count_lines_with_prefix(stream, "scan"));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Counts the newlines of a stream of three lines, one of them empty. */
static void test_stream_count_lines_counts_every_newline(void)
{
    FILE *stream = stream_holding("a\nb\n\n");

    TEST_ASSERT_EQUAL_UINT64(3U, stream_count_lines(stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_field_count_matches_a_whole_string_value);
    RUN_TEST(test_field_count_matches_a_whole_number);
    RUN_TEST(test_field_count_matches_null_and_not_the_string_null);
    RUN_TEST(test_line_count_equal_compares_whole_lines);
    RUN_TEST(test_line_count_with_prefix_counts_lines_that_begin_with_it);
    RUN_TEST(test_stream_count_lines_counts_every_newline);
    return UNITY_END();
}
