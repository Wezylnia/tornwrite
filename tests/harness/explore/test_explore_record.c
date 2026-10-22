#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <explore/explore.h>
#include <explore/record.h>
#include <scan/scan.h>
#include <unity.h>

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

    char actual[512] = {0};
    const size_t read_count = fread(actual, 1U, sizeof(actual) - 1U, stream);
    TEST_ASSERT_EQUAL_UINT(strlen(expected), read_count);
    TEST_ASSERT_EQUAL_STRING(expected, actual);
}

static void test_case_without_violation_is_written_as_one_line_in_field_order(void)
{
    const struct explore_case_result result = {
        .run_count = 3U,
        .pruned_run_count = 1U,
        .state_count = 2U,
        .violating_run_count = 0U,
        .first_violation_run = 0U,
        .complete = true,
        .violation_rule = NULL,
        .details = NULL,
        .violation_choices = NULL,
        .violation_choice_count = 0U,
    };
    const struct explore_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 5U,
        .limits = {.max_value_changes = 0U, .max_runs_per_case = 8U, .prune_states = true},
        .result = &result,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"explore_result\",\"library\":\"littlefs\","
        "\"workload_seed\":7,\"cut_operation_index\":5,\"max_value_changes\":0,"
        "\"max_runs_per_case\":8,\"state_pruning\":true,\"run_count\":3,\"pruned_run_count\":1,"
        "\"state_count\":2,\"violating_run_count\":0,\"first_violation_run\":0,\"complete\":true,"
        "\"violation_rule\":null,\"details\":\"no explored run violated an oracle rule\","
        "\"choice_sequence\":[]}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_violating_case_carries_its_rule_details_and_choices(void)
{
    const uint32_t choices[2] = {0U, 2U};
    const struct explore_case_result result = {
        .run_count = 4U,
        .pruned_run_count = 0U,
        .state_count = 3U,
        .violating_run_count = 1U,
        .first_violation_run = 2U,
        .complete = false,
        .violation_rule = "cut_partial_value",
        .details = "recovered state is neither complete update state",
        .violation_choices = (uint32_t *)choices,
        .violation_choice_count = 2U,
    };
    const struct explore_record record = {
        .library = "flashdb",
        .workload_seed = 9U,
        .cut_operation_index = 156U,
        .limits = {.max_value_changes = 2U, .max_runs_per_case = 16U, .prune_states = false},
        .result = &result,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"explore_result\",\"library\":\"flashdb\","
        "\"workload_seed\":9,\"cut_operation_index\":156,\"max_value_changes\":2,"
        "\"max_runs_per_case\":16,\"state_pruning\":false,\"run_count\":4,\"pruned_run_count\":0,"
        "\"state_count\":3,\"violating_run_count\":1,\"first_violation_run\":2,\"complete\":false,"
        "\"violation_rule\":\"cut_partial_value\","
        "\"details\":\"recovered state is neither complete update state\","
        "\"choice_sequence\":[0,2]}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_invalid_records_write_no_bytes(void)
{
    const struct explore_case_result result = {
        .run_count = 1U,
        .complete = true,
    };
    const struct explore_record no_library = {
        .library = NULL,
        .workload_seed = 1U,
        .cut_operation_index = 1U,
        .limits = {.max_value_changes = 0U, .max_runs_per_case = 1U, .prune_states = true},
        .result = &result,
    };
    const struct explore_case_result violation = {
        .run_count = 1U,
        .violating_run_count = 1U,
        .first_violation_run = 1U,
        .violation_rule = "cut_partial_value",
        .details = NULL,
    };
    const struct explore_record violation_without_details = {
        .library = "littlefs",
        .workload_seed = 1U,
        .cut_operation_index = 1U,
        .limits = {.max_value_changes = 0U, .max_runs_per_case = 1U, .prune_states = true},
        .result = &violation,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, explore_record_write(stream, &no_library));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_record_write(stream, &violation_without_details));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, explore_record_write(NULL, &no_library));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, explore_record_write(stream, NULL));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0L, ftell(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_case_without_violation_is_written_as_one_line_in_field_order);
    RUN_TEST(test_violating_case_carries_its_rule_details_and_choices);
    RUN_TEST(test_invalid_records_write_no_bytes);
    return UNITY_END();
}
