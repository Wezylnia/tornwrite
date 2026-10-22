#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <scan/record.h>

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

    char actual[1024] = {0};
    const size_t read_count = fread(actual, 1U, sizeof(actual) - 1U, stream);
    TEST_ASSERT_EQUAL_UINT(strlen(expected), read_count);
    TEST_ASSERT_EQUAL_STRING(expected, actual);
}

static struct scan_record clean_cut_record(void)
{
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 0U,
        .cut_operation_index = 1U,
        .fault_model = SCAN_FAULT_CLEAN_CUT,
        .choice_sequence = NULL,
        .choice_count = 0U,
        .violation_rule = NULL,
        .details = "ok",
    };
    return record;
}

static void test_record_escapes_strings_and_writes_choices_in_order(void)
{
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","
        "\"workload_seed\":42,\"cut_operation_index\":8,"
        "\"fault_model\":\"torn_program\",\"choice_sequence\":[2,0,19],"
        "\"violation_rule\":\"lost acknowledged write\","
        "\"details\":\"line one\\nquoted \\\"text\\\" and \\\\ slash\"}\n";
    const uint32_t choices[] = {2U, 0U, 19U};
    const struct scan_record record = {
        .library = "littlefs",
        .workload_seed = 42U,
        .cut_operation_index = 8U,
        .fault_model = SCAN_FAULT_TORN_PROGRAM,
        .choice_sequence = choices,
        .choice_count = sizeof(choices) / sizeof(choices[0]),
        .violation_rule = "lost acknowledged write",
        .details = "line one\nquoted \"text\" and \\ slash",
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_success_record_uses_null_violation_and_empty_choices(void)
{
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","
        "\"workload_seed\":0,\"cut_operation_index\":1,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\"ok\"}\n";
    const struct scan_record record = clean_cut_record();
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_every_short_control_character_and_other_controls_are_escaped(void)
{
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","
        "\"workload_seed\":0,\"cut_operation_index\":1,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[],\"violation_rule\":null,"
        "\"details\":\"\\b\\f\\n\\r\\t\\u0001\"}\n";
    struct scan_record record = clean_cut_record();
    record.details = "\b\f\n\r\t\001";
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_valid_utf8_sequences_of_every_length_are_preserved(void)
{
    static const char utf8_text[] = "\xC2\x80\xDF\xBF\xE0\xA0\x80\xE1\x80\x80\xEC\xBF\xBF"
                                    "\xED\x9F\xBF\xEE\x80\x80\xEF\xBF\xBF\xF0\x90\x80\x80"
                                    "\xF1\x80\x80\x80\xF3\xBF\xBF\xBF\xF4\x8F\xBF\xBF";
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","
        "\"workload_seed\":0,\"cut_operation_index\":1,\"fault_model\":\"clean_cut\","
        "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\""
        "\xC2\x80\xDF\xBF\xE0\xA0\x80\xE1\x80\x80\xEC\xBF\xBF"
        "\xED\x9F\xBF\xEE\x80\x80\xEF\xBF\xBF\xF0\x90\x80\x80"
        "\xF1\x80\x80\x80\xF3\xBF\xBF\xBF\xF4\x8F\xBF\xBF\"}\n";
    struct scan_record record = clean_cut_record();
    record.details = utf8_text;
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    expect_stream_text(stream, expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_malformed_utf8_sequences_are_rejected_without_output(void)
{
    static const char *const invalid_values[] = {
        "\x80",
        "\xC0\xAF",
        "\xC2",
        "\xC2"
        "A",
        "\xE0\x80\x80",
        "\xED\xA0\x80",
        "\xE1\x80"
        "A",
        "\xF0\x80\x80\x80",
        "\xF1\x80\x80"
        "A",
        "\xF4\x90\x80\x80",
        "\xF5\x80\x80\x80",
    };
    struct scan_record record = clean_cut_record();
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    for (size_t index = 0U; index < sizeof(invalid_values) / sizeof(invalid_values[0]); ++index) {
        record.details = invalid_values[index];
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    }
    record.details = "ok";
    record.violation_rule = invalid_values[4];
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_EQUAL_INT(EOF, fgetc(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_structurally_invalid_records_are_rejected_without_output(void)
{
    struct scan_record record = clean_cut_record();
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    record.cut_operation_index = 0U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    record.cut_operation_index = 1U;
    record.fault_model = SCAN_FAULT_INVALID;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    record.fault_model = SCAN_FAULT_CLEAN_CUT;
    record.choice_count = 1U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    record.choice_count = 0U;
    record.library = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    record.library = "littlefs";
    record.details = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, &record));
    record.details = "ok";
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(NULL, &record));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_record_write(stream, NULL));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_EQUAL_INT(EOF, fgetc(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_every_fault_model_has_its_stable_name(void)
{
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","
        "\"workload_seed\":9,\"cut_operation_index\":2,\"fault_model\":\"torn_erase\","
        "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\"ok\"}\n"
        "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","
        "\"workload_seed\":9,\"cut_operation_index\":2,\"fault_model\":\"weak_sector\","
        "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\"ok\"}\n";
    const enum scan_fault_model fault_models[] = {SCAN_FAULT_TORN_ERASE, SCAN_FAULT_WEAK_SECTOR};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    for (size_t index = 0U; index < sizeof(fault_models) / sizeof(fault_models[0]); ++index) {
        struct scan_record record = clean_cut_record();
        record.workload_seed = 9U;
        record.cut_operation_index = 2U;
        record.fault_model = fault_models[index];
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_record_write(stream, &record));
    }
    expect_stream_text(stream, expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_write_to_read_only_stream_reports_io_error(void)
{
    const struct scan_record record = clean_cut_record();
    FILE *stream = fopen("/dev/null", "rb");
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_IO_ERROR, scan_record_write(stream, &record));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_record_escapes_strings_and_writes_choices_in_order);
    RUN_TEST(test_success_record_uses_null_violation_and_empty_choices);
    RUN_TEST(test_every_short_control_character_and_other_controls_are_escaped);
    RUN_TEST(test_valid_utf8_sequences_of_every_length_are_preserved);
    RUN_TEST(test_malformed_utf8_sequences_are_rejected_without_output);
    RUN_TEST(test_structurally_invalid_records_are_rejected_without_output);
    RUN_TEST(test_every_fault_model_has_its_stable_name);
    RUN_TEST(test_write_to_read_only_stream_reports_io_error);
    return UNITY_END();
}
