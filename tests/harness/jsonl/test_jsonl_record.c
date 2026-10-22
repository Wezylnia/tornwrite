/* Statuses that no test returns, with their reasons. JSONL_STATUS_NO_MEMORY is not reached: an
 * allocation failure in this host module is not simulated. JSONL_STATUS_COUNTER_OVERFLOW is not
 * reached: the text of one record would need SIZE_MAX bytes. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <jsonl/jsonl.h>

#include "inexact_assertions.h"
#include "input_generator.h"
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

/* Creates a record holding one string member `value`, and returns the status of writing it. */
static enum jsonl_status put_text_value(const char *value)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    const enum jsonl_status status = jsonl_put_string(record, "c", value);
    jsonl_record_destroy(record);
    return status;
}

static void test_utf8_code_point_boundaries_are_accepted_and_refused_at_their_limits(void)
{
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, put_text_value("\x7F"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, put_text_value("\xC2\x80"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, put_text_value("\xDF\xBF"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, put_text_value("\xE0\xA0\x80"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, put_text_value("\xED\x9F\xBF"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, put_text_value("\xEE\x80\x80"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, put_text_value("\xEF\xBF\xBF"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, put_text_value("\xF0\x90\x80\x80"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, put_text_value("\xF4\x8F\xBF\xBF"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, put_text_value("\xC1\xBF"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, put_text_value("\xE0\x9F\xBF"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, put_text_value("\xED\xA0\x80"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, put_text_value("\xF4\x90\x80\x80"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, put_text_value("\xF5\x80\x80\x80"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, put_text_value("\x80"));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_INVALID_ARGUMENT, put_text_value("\xF0\x90\x80"));
}

static void test_empty_key_and_empty_value_are_written_as_empty_strings(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_string(record, "", ""));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_end_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_write_line(record, stream));
    expect_stream_text(stream, "{\"\":\"\"}\n");
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    jsonl_record_destroy(record);
}

static void test_write_to_a_read_only_stream_reports_io_error_and_keeps_the_record(void)
{
    struct jsonl_record *record = NULL;
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_uint(record, "n", 7U));
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_end_object(record));
    FILE *read_only = fopen("/dev/null", "rb");
    TEST_ASSERT_NOT_NULL_MESSAGE(read_only, "the read-only stream cannot be opened");
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_IO_ERROR, jsonl_write_line(record, read_only));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(read_only));
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_write_line(record, stream));
    expect_stream_text(stream, "{\"n\":7}\n");
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    jsonl_record_destroy(record);
}

#define JSONL_GENERATED_CASES      64U
#define JSONL_GENERATED_TEXT_BYTES 24U
#define JSONL_LINE_BYTES           256U

static const uint64_t jsonl_seeds[] = {UINT64_C(0x20261018), UINT64_C(0),
                                       UINT64_C(0xFFFFFFFFFFFFFFFF)};

/* Stops the test, naming the seed and the case index of a generated check that failed. */
static void fail_jsonl_case(uint64_t seed, size_t index)
{
    char message[64];
    (void)snprintf(message, sizeof(message), "seed %llu, case %zu", (unsigned long long)seed,
                   index);
    TEST_FAIL_MESSAGE(message);
}

/* Copies the one line that `record` writes into `line`. */
static void read_record_line(struct jsonl_record *record, char *line, size_t capacity)
{
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL_MESSAGE(stream, "the record cannot be written to a temporary file");
    TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_write_line(record, stream));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    const size_t count = fread(line, 1U, capacity - 1U, stream);
    line[count] = '\0';
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* The model of a JSON string member: a quote and a backslash are escaped, and every other
 * printable byte is copied. */
static void model_escape(const char *value, char *escaped)
{
    size_t out = 0U;
    for (size_t index = 0U; value[index] != '\0'; ++index) {
        if (value[index] == '"' || value[index] == '\\') {
            escaped[out] = '\\';
            ++out;
        }
        escaped[out] = value[index];
        ++out;
    }
    escaped[out] = '\0';
}

static void expect_generated_strings_escape_as_modelled(uint64_t seed)
{
    struct input_generator generator = {seed};
    size_t quote_cases = 0U;
    size_t backslash_cases = 0U;
    for (size_t index = 0U; index < JSONL_GENERATED_CASES; ++index) {
        char value[JSONL_GENERATED_TEXT_BYTES + 1U] = {0};
        char escaped[(2U * JSONL_GENERATED_TEXT_BYTES) + 1U] = {0};
        char expected[JSONL_LINE_BYTES] = {0};
        char line[JSONL_LINE_BYTES] = {0};
        const size_t length = (size_t)input_generator_below(&generator, JSONL_GENERATED_TEXT_BYTES);
        for (size_t offset = 0U; offset < length; ++offset) {
            value[offset] = (char)(0x20U + (uint32_t)input_generator_below(&generator, 95U));
        }
        model_escape(value, escaped);
        (void)snprintf(expected, sizeof(expected), "{\"value\":\"%s\"}\n", escaped);
        struct jsonl_record *record = NULL;
        TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
        TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
        TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_string(record, "value", value));
        TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_end_object(record));
        read_record_line(record, line, sizeof(line));
        jsonl_record_destroy(record);
        if (strcmp(expected, line) != 0) {
            fail_jsonl_case(seed, index);
        }
        if (strchr(value, '"') != NULL) {
            ++quote_cases;
        }
        if (strchr(value, '\\') != NULL) {
            ++backslash_cases;
        }
    }
    ASSERT_CLASS_REACHED(quote_cases);
    ASSERT_CLASS_REACHED(backslash_cases);
}

static void expect_generated_integers_print_as_decimal(uint64_t seed)
{
    struct input_generator generator = {seed};
    for (size_t index = 0U; index < JSONL_GENERATED_CASES; ++index) {
        const uint64_t unsigned_value = input_generator_next(&generator);
        const int64_t signed_value = (int64_t)input_generator_next(&generator);
        char expected[JSONL_LINE_BYTES] = {0};
        char line[JSONL_LINE_BYTES] = {0};
        (void)snprintf(expected, sizeof(expected), "{\"u\":%llu,\"i\":%lld}\n",
                       (unsigned long long)unsigned_value, (long long)signed_value);
        struct jsonl_record *record = NULL;
        TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_record_create(&record));
        TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_begin_object(record));
        TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_uint(record, "u", unsigned_value));
        TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_put_int(record, "i", signed_value));
        TEST_ASSERT_EQUAL_INT(JSONL_STATUS_OK, jsonl_end_object(record));
        read_record_line(record, line, sizeof(line));
        jsonl_record_destroy(record);
        if (strcmp(expected, line) != 0) {
            fail_jsonl_case(seed, index);
        }
    }
}

static void test_generated_strings_escape_as_the_model_for_three_seeds(void)
{
    for (size_t seed_index = 0U; seed_index < sizeof(jsonl_seeds) / sizeof(jsonl_seeds[0]);
         ++seed_index) {
        expect_generated_strings_escape_as_modelled(jsonl_seeds[seed_index]);
    }
}

static void test_generated_integers_print_as_decimal_for_three_seeds(void)
{
    for (size_t seed_index = 0U; seed_index < sizeof(jsonl_seeds) / sizeof(jsonl_seeds[0]);
         ++seed_index) {
        expect_generated_integers_print_as_decimal(jsonl_seeds[seed_index]);
    }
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
    RUN_TEST(test_utf8_code_point_boundaries_are_accepted_and_refused_at_their_limits);
    RUN_TEST(test_empty_key_and_empty_value_are_written_as_empty_strings);
    RUN_TEST(test_write_to_a_read_only_stream_reports_io_error_and_keeps_the_record);
    RUN_TEST(test_generated_strings_escape_as_the_model_for_three_seeds);
    RUN_TEST(test_generated_integers_print_as_decimal_for_three_seeds);
    return UNITY_END();
}
