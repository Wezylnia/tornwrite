#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <jsonl/jsonl.h>

#include "unity.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static void expect_stream_text(FILE *stream, const char *expected)
{
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));

    char actual[256] = {0};
    const size_t read_count = fread(actual, 1U, sizeof(actual) - 1U, stream);
    TEST_ASSERT_EQUAL_UINT(strlen(expected), read_count);
    TEST_ASSERT_EQUAL_STRING(expected, actual);
}

static void test_object_with_each_scalar_kind_and_array_has_exact_encoding(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_string(record, "name", "x"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_uint(record, "count", 3U));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_int(record, "delta", -2));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_null(record, "missing"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_key(record, "values"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_array(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_add_uint(record, 1U));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_add_uint(record, 2U));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_end_array(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_end_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_write_line(record, stream));

    expect_stream_text(stream, "{\"name\":\"x\",\"count\":3,\"delta\":-2,\"missing\":null,"
                               "\"values\":[1,2]}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    jsonl_record_destroy(record);
}

static void test_string_escapes_quotes_backslashes_and_control_bytes(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK,
                          jsonl_put_string(record, "text", "a\"b\\c\n\t\r\b\f\001"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_end_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_write_line(record, stream));

    expect_stream_text(stream, "{\"text\":\"a\\\"b\\\\c\\n\\t\\r\\b\\f\\u0001\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    jsonl_record_destroy(record);
}

static void test_valid_multibyte_utf8_is_written_verbatim(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_string(record, "a", "\xC3\xA9"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_string(record, "b", "\xE2\x82\xAC"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_end_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_write_line(record, stream));

    expect_stream_text(stream, "{\"a\":\"\xC3\xA9\",\"b\":\"\xE2\x82\xAC\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    jsonl_record_destroy(record);
}

static void test_invalid_utf8_string_is_rejected_and_nothing_is_written(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_put_string(record, "bad", "\xC3"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT,
                          jsonl_put_string(record, "surrogate", "\xED\xA0\x80"));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_write_line(record, stream));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT64(0, (int64_t)ftell(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    jsonl_record_destroy(record);
}

static void test_key_outside_object_is_rejected(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));

    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_key(record, "loose"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_array(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_key(record, "inside_array"));

    jsonl_record_destroy(record);
}

static void test_value_without_key_inside_object_is_rejected(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));

    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_add_uint(record, 1U));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_begin_array(record));

    jsonl_record_destroy(record);
}

static void test_unbalanced_containers_and_second_top_level_value_are_rejected(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_end_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_write_line(record, stream));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_write_line(record, stream));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_end_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_begin_array(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_add_uint(record, 9U));

    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    jsonl_record_destroy(record);
}

static void test_null_arguments_are_rejected(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_record_create(NULL));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));

    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_begin_object(NULL));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_key(record, NULL));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_put_string(record, "k", NULL));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_write_line(record, NULL));

    jsonl_record_destroy(record);
    jsonl_record_destroy(NULL);
}

static void test_unsigned_and_signed_extremes_are_printed_in_full(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_uint(record, "max", UINT64_MAX));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_int(record, "min", INT64_MIN));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_end_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_write_line(record, stream));

    expect_stream_text(stream, "{\"max\":18446744073709551615,\"min\":-9223372036854775808}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    jsonl_record_destroy(record);
}

static void test_nesting_deeper_than_the_limit_is_rejected(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));

    for (uint32_t level = 0U; level < JSONL_MAX_DEPTH; ++level) {
        TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_array(record));
    }
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_begin_array(record));

    jsonl_record_destroy(record);
}

static void test_record_can_be_written_twice_with_identical_lines(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_uint(record, "n", 5U));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_end_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_write_line(record, stream));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_write_line(record, stream));

    expect_stream_text(stream, "{\"n\":5}\n{\"n\":5}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    jsonl_record_destroy(record);
}

static void test_key_without_value_blocks_the_line(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_key(record, "waiting"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_end_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_write_line(record, stream));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_EQUAL_INT(EOF, fgetc(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    jsonl_record_destroy(record);
}

static void test_rejected_string_member_leaves_the_record_unchanged(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_put_string(record, "bad", "\xC3"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_put_string(record, "missing", NULL));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_uint(record, "n", 1U));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_end_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_write_line(record, stream));

    expect_stream_text(stream, "{\"n\":1}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    jsonl_record_destroy(record);
}

static void test_boolean_members_are_written_as_json_literals(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_bool(record, "on", true));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_bool(record, "off", false));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_end_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_write_line(record, stream));

    expect_stream_text(stream, "{\"on\":true,\"off\":false}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    jsonl_record_destroy(record);
}

static void test_boolean_member_with_null_record_is_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, jsonl_put_bool(NULL, "on", true));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_object_with_each_scalar_kind_and_array_has_exact_encoding);
    RUN_TEST(test_string_escapes_quotes_backslashes_and_control_bytes);
    RUN_TEST(test_valid_multibyte_utf8_is_written_verbatim);
    RUN_TEST(test_invalid_utf8_string_is_rejected_and_nothing_is_written);
    RUN_TEST(test_key_outside_object_is_rejected);
    RUN_TEST(test_value_without_key_inside_object_is_rejected);
    RUN_TEST(test_unbalanced_containers_and_second_top_level_value_are_rejected);
    RUN_TEST(test_null_arguments_are_rejected);
    RUN_TEST(test_unsigned_and_signed_extremes_are_printed_in_full);
    RUN_TEST(test_nesting_deeper_than_the_limit_is_rejected);
    RUN_TEST(test_record_can_be_written_twice_with_identical_lines);
    RUN_TEST(test_key_without_value_blocks_the_line);
    RUN_TEST(test_rejected_string_member_leaves_the_record_unchanged);
    RUN_TEST(test_boolean_members_are_written_as_json_literals);
    RUN_TEST(test_boolean_member_with_null_record_is_rejected);
    return UNITY_END();
}
