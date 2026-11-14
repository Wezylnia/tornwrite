/* Statuses that no test returns: NO_MEMORY from the record builder, an allocation failure in a host
 * module, and COUNTER_OVERFLOW, a 64-bit counter overflow that no record in the tests reaches. */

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

    char actual[1024] = {0};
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
        "{\"schema_version\":2,\"record_type\":\"explore_result\",\"library\":\"littlefs\","
        "\"workload_seed\":7,\"cut_operation_index\":5,\"cut_kind\":\"program\",\"max_value_"
        "changes\":0,"
        "\"max_runs_per_case\":8,\"state_pruning\":true,\"retry_interrupted_update\":false,"
        "\"preload_before_update\":false,\"choose_completed_units\":false,\"resident_keys\":false,"
        "\"preload_collection\":false,\"program_settles_unstable_bits\":false,\"max_mixed_bytes\":"
        "0,\"max_erase_deviations\":0,\"hold_reads_until_released\":false,\"run_count\":3,\"pruned_"
        "run_count\":1,"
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
        "{\"schema_version\":2,\"record_type\":\"explore_result\",\"library\":\"flashdb\","
        "\"workload_seed\":9,\"cut_operation_index\":156,\"cut_kind\":\"program\",\"max_value_"
        "changes\":2,"
        "\"max_runs_per_case\":16,\"state_pruning\":false,\"retry_interrupted_update\":false,"
        "\"preload_before_update\":false,\"choose_completed_units\":false,\"resident_keys\":false,"
        "\"preload_collection\":false,\"program_settles_unstable_bits\":false,\"max_mixed_bytes\":"
        "0,\"max_erase_deviations\":0,\"hold_reads_until_released\":false,\"run_count\":4,\"pruned_"
        "run_count\":0,"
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

/* An exploration with the retry writes its records under the record type explore_retry_result. */
static void test_retry_case_is_written_under_its_own_record_type(void)
{
    const struct explore_case_result result = {.run_count = 1U, .complete = true};
    const struct explore_record record = {
        .library = "littlefs",
        .workload_seed = 1U,
        .cut_operation_index = 1U,
        .limits = {.max_value_changes = 0U, .max_runs_per_case = 1U, .prune_states = true},
        .retry_interrupted_update = true,
        .result = &result,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":2,\"record_type\":\"explore_retry_result\",\"library\":\"littlefs\","
        "\"workload_seed\":1,\"cut_operation_index\":1,\"cut_kind\":\"program\",\"max_value_"
        "changes\":0,"
        "\"max_runs_per_case\":1,\"state_pruning\":true,\"retry_interrupted_update\":true,"
        "\"preload_before_update\":false,\"choose_completed_units\":false,\"resident_keys\":false,"
        "\"preload_collection\":false,\"program_settles_unstable_bits\":false,\"max_mixed_bytes\":"
        "0,\"max_erase_deviations\":0,\"hold_reads_until_released\":false,\"run_count\":1,\"pruned_"
        "run_count\":0,"
        "\"state_count\":0,\"violating_run_count\":0,\"first_violation_run\":0,\"complete\":true,"
        "\"violation_rule\":null,\"details\":\"no explored run violated an oracle rule\","
        "\"choice_sequence\":[]}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* An exploration with the preload writes its records under the type explore_preload_result. */
static void test_preload_case_is_written_under_its_own_record_type(void)
{
    const struct explore_case_result result = {.run_count = 1U, .complete = true};
    const struct explore_record record = {
        .library = "littlefs",
        .workload_seed = 1U,
        .cut_operation_index = 1U,
        .limits = {.max_value_changes = 0U, .max_runs_per_case = 1U, .prune_states = true},
        .preload_before_update = true,
        .result = &result,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":2,\"record_type\":\"explore_preload_result\",\"library\":\"littlefs\","
        "\"workload_seed\":1,\"cut_operation_index\":1,\"cut_kind\":\"program\",\"max_value_"
        "changes\":0,"
        "\"max_runs_per_case\":1,\"state_pruning\":true,\"retry_interrupted_update\":false,"
        "\"preload_before_update\":true,\"choose_completed_units\":false,\"resident_keys\":false,"
        "\"preload_collection\":false,\"program_settles_unstable_bits\":false,\"max_mixed_bytes\":"
        "0,\"max_erase_deviations\":0,\"hold_reads_until_released\":false,\"run_count\":1,\"pruned_"
        "run_count\":0,"
        "\"state_count\":0,\"violating_run_count\":0,\"first_violation_run\":0,\"complete\":true,"
        "\"violation_rule\":null,\"details\":\"no explored run violated an oracle rule\","
        "\"choice_sequence\":[]}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* Writes a one-run record of LittleFS with the given options and checks its whole line, which
 * starts with the record type `record_type`. */
static void expect_record_type(bool retry, bool preload, bool units, const char *record_type)
{
    const struct explore_case_result result = {.run_count = 1U, .complete = true};
    const struct explore_record record = {
        .library = "littlefs",
        .workload_seed = 1U,
        .cut_operation_index = 1U,
        .limits = {.max_value_changes = 0U, .max_runs_per_case = 1U, .prune_states = true},
        .retry_interrupted_update = retry,
        .preload_before_update = preload,
        .choose_completed_units = units,
        .result = &result,
    };
    char expected[1024];
    (void)snprintf(
        expected, sizeof(expected),
        "{\"schema_version\":2,\"record_type\":\"%s\",\"library\":\"littlefs\","
        "\"workload_seed\":1,\"cut_operation_index\":1,\"cut_kind\":\"program\",\"max_value_"
        "changes\":0,"
        "\"max_runs_per_case\":1,\"state_pruning\":true,\"retry_interrupted_update\":%s,\"preload_"
        "before_update\":%s,\"choose_completed_units\":%s,\"resident_keys\":false,\"preload_"
        "collection\":false,\"program_settles_unstable_bits\":false,\"max_mixed_bytes\":0,\"max_"
        "erase_deviations\":0,\"hold_reads_until_released\":false,\"run_count\":1,"
        "\"pruned_run_count\":0,\"state_count\":0,\"violating_run_count\":0,"
        "\"first_violation_run\":0,\"complete\":true,\"violation_rule\":null,"
        "\"details\":\"no explored run violated an oracle rule\","
        "\"choice_sequence\":[]}\n",
        record_type, retry ? "true" : "false", preload ? "true" : "false",
        units ? "true" : "false");
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_record_write(stream, &record));
    expect_stream_text(stream, expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* An exploration whose completed units are chosen writes its records under explore_units_result. */
static void test_units_case_is_written_under_its_own_record_type(void)
{
    expect_record_type(false, false, true, "explore_units_result");
}

/* With the preload and the retry too, the word units follows the first word, and the preload comes
 * before the retry. */
static void test_units_preload_retry_case_puts_its_words_in_order(void)
{
    expect_record_type(true, true, true, "explore_units_preload_retry_result");
}

/* A zero cut index is not a program operation, so the record is refused and no bytes are written.
 */
static void test_zero_cut_index_writes_no_bytes(void)
{
    const struct explore_case_result result = {.run_count = 1U, .complete = true};
    const struct explore_record record = {
        .library = "littlefs",
        .workload_seed = 1U,
        .cut_operation_index = 0U,
        .limits = {.max_value_changes = 0U, .max_runs_per_case = 1U, .prune_states = true},
        .result = &result,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, explore_record_write(stream, &record));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0L, ftell(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A choice count without a sequence is refused, because the record would name choices it does not
 * hold. */
static void test_choice_count_without_a_sequence_is_refused(void)
{
    const struct explore_case_result result = {
        .run_count = 1U,
        .violating_run_count = 1U,
        .first_violation_run = 1U,
        .violation_rule = "cut_partial_value",
        .details = "recovered state is neither complete update state",
        .violation_choices = NULL,
        .violation_choice_count = 1U,
    };
    const struct explore_record record = {
        .library = "flashdb",
        .workload_seed = 1U,
        .cut_operation_index = 1U,
        .limits = {.max_value_changes = 1U, .max_runs_per_case = 1U, .prune_states = true},
        .result = &result,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, explore_record_write(stream, &record));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0L, ftell(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* The first cut index is the smallest valid one, so a record with it is written. */
static void test_cut_index_one_is_written(void)
{
    const struct explore_case_result result = {.run_count = 1U, .complete = true};
    const struct explore_record record = {
        .library = "littlefs",
        .workload_seed = 1U,
        .cut_operation_index = 1U,
        .limits = {.max_value_changes = 0U, .max_runs_per_case = 1U, .prune_states = true},
        .result = &result,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_record_write(stream, &record));
    /* A case with one run and no violation: the run count is 1, nothing is pruned or violated, and
     * the case is complete. Every other field is the input's zero, as the record schema gives it.
     */
    static const char expected[] =
        "{\"schema_version\":2,\"record_type\":\"explore_result\",\"library\":\"littlefs\","
        "\"workload_seed\":1,\"cut_operation_index\":1,\"cut_kind\":\"program\",\"max_value_"
        "changes\":0,"
        "\"max_runs_per_case\":1,\"state_pruning\":true,\"retry_interrupted_update\":false,"
        "\"preload_before_update\":false,\"choose_completed_units\":false,\"resident_keys\":false,"
        "\"preload_collection\":false,\"program_settles_unstable_bits\":false,\"max_mixed_bytes\":"
        "0,\"max_erase_deviations\":0,\"hold_reads_until_released\":false,\"run_count\":1,"
        "\"pruned_run_count\":0,\"state_count\":0,\"violating_run_count\":0,"
        "\"first_violation_run\":0,\"complete\":true,\"violation_rule\":null,"
        "\"details\":\"no explored run violated an oracle rule\",\"choice_sequence\":[]}\n";
    char actual[1024] = {0};
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_EQUAL_UINT(strlen(expected), fread(actual, 1U, sizeof(actual) - 1U, stream));
    TEST_ASSERT_EQUAL_STRING(expected, actual);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* The largest 64-bit seed and run limit and the largest 32-bit value-change budget are written in
 * full. */
static void test_largest_seed_and_limits_are_written_in_full(void)
{
    const struct explore_case_result result = {0};
    const struct explore_record record = {
        .library = "littlefs",
        .workload_seed = UINT64_MAX,
        .cut_operation_index = 1U,
        .limits = {.max_value_changes = UINT32_MAX,
                   .max_runs_per_case = UINT64_MAX,
                   .prune_states = false},
        .result = &result,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_record_write(stream, &record));
    expect_stream_text(
        stream, "{\"schema_version\":2,\"record_type\":\"explore_result\",\"library\":\"littlefs\","
                "\"workload_seed\":18446744073709551615,\"cut_operation_index\":1,"
                "\"cut_kind\":\"program\",\"max_value_changes\":4294967295,\"max_runs_per_case\":"
                "18446744073709551615,"
                "\"state_pruning\":false,\"retry_interrupted_update\":false,\"preload_before_"
                "update\":false,\"choose_completed_units\":false,\"resident_keys\":false,\"preload_"
                "collection\":false,\"program_settles_unstable_bits\":false,\"max_mixed_bytes\":0,"
                "\"max_erase_deviations\":0,\"hold_reads_until_released\":false,\"run_count\":0,"
                "\"pruned_run_count\":0,\"state_count\":0,"
                "\"violating_run_count\":0,\"first_violation_run\":0,\"complete\":false,"
                "\"violation_rule\":null,\"details\":\"no explored run violated an oracle rule\","
                "\"choice_sequence\":[]}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A stream that cannot be written makes the writer return IO_ERROR. */
static void test_read_only_stream_reports_io_error(void)
{
    const struct explore_case_result result = {.run_count = 1U, .complete = true};
    const struct explore_record record = {
        .library = "littlefs",
        .workload_seed = 1U,
        .cut_operation_index = 1U,
        .limits = {.max_value_changes = 0U, .max_runs_per_case = 1U, .prune_states = true},
        .result = &result,
    };
    FILE *stream = fopen("/dev/null", "r");
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_IO_ERROR, explore_record_write(stream, &record));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_record_with_each_new_switch_writes_its_value_in_version_two(void)
{
    const struct explore_case_result result = {
        .run_count = 1U,
        .pruned_run_count = 0U,
        .state_count = 1U,
        .violating_run_count = 0U,
        .first_violation_run = 0U,
        .complete = true,
        .violation_rule = NULL,
        .details = NULL,
        .violation_choices = NULL,
        .violation_choice_count = 0U,
    };
    const struct explore_record record = {
        .library = "flashdb",
        .workload_seed = 3U,
        .cut_operation_index = 9U,
        .limits = {.max_value_changes = 1U,
                   .max_runs_per_case = 4U,
                   .prune_states = false,
                   .program_settles_unstable_bits = true,
                   .max_mixed_bytes = 3U,
                   .max_erase_deviations = 2U,
                   .hold_reads_until_released = true},
        .result = &result,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":2,\"record_type\":\"explore_result\",\"library\":\"flashdb\","
        "\"workload_seed\":3,\"cut_operation_index\":9,\"cut_kind\":\"program\",\"max_value_"
        "changes\":1,"
        "\"max_runs_per_case\":4,\"state_pruning\":false,\"retry_interrupted_update\":false,"
        "\"preload_before_update\":false,\"choose_completed_units\":false,\"resident_keys\":false,"
        "\"preload_collection\":false,\"program_settles_unstable_bits\":true,"
        "\"max_mixed_bytes\":3,\"max_erase_deviations\":2,\"hold_reads_until_released\":true,"
        "\"run_count\":1,\"pruned_run_count\":0,\"state_count\":1,\"violating_run_count\":0,"
        "\"first_violation_run\":0,\"complete\":true,\"violation_rule\":null,"
        "\"details\":\"no explored run violated an oracle rule\",\"choice_sequence\":[]}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A record of an exploration with the preload and the collection plan writes the collection switch
 * as true and the record type explore_preload_result, with the other workload fields false. */
static void test_collection_case_states_the_collection_switch_in_its_record(void)
{
    const struct explore_case_result result = {.run_count = 1U, .complete = true};
    const struct explore_record record = {
        .library = "littlefs",
        .workload_seed = 1U,
        .cut_operation_index = 1U,
        .limits = {.max_value_changes = 0U, .max_runs_per_case = 1U, .prune_states = true},
        .preload_before_update = true,
        .preload_collection = true,
        .result = &result,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":2,\"record_type\":\"explore_preload_result\",\"library\":\"littlefs\","
        "\"workload_seed\":1,\"cut_operation_index\":1,\"cut_kind\":\"program\",\"max_value_"
        "changes\":0,"
        "\"max_runs_per_case\":1,\"state_pruning\":true,\"retry_interrupted_update\":false,"
        "\"preload_before_update\":true,\"choose_completed_units\":false,\"resident_keys\":false,"
        "\"preload_collection\":true,\"program_settles_unstable_bits\":false,\"max_mixed_bytes\":0,"
        "\"max_erase_deviations\":0,\"hold_reads_until_released\":false,\"run_count\":1,"
        "\"pruned_run_count\":0,\"state_count\":0,\"violating_run_count\":0,"
        "\"first_violation_run\":0,\"complete\":true,\"violation_rule\":null,"
        "\"details\":\"no explored run violated an oracle rule\",\"choice_sequence\":[]}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A record of an exploration with the preload and resident keys writes the resident switch as true
 * and the collection switch as false, under the record type explore_preload_result. */
static void test_resident_case_states_the_resident_switch_in_its_record(void)
{
    const struct explore_case_result result = {.run_count = 1U, .complete = true};
    const struct explore_record record = {
        .library = "littlefs",
        .workload_seed = 1U,
        .cut_operation_index = 1U,
        .limits = {.max_value_changes = 0U, .max_runs_per_case = 1U, .prune_states = true},
        .preload_before_update = true,
        .resident_keys = true,
        .result = &result,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":2,\"record_type\":\"explore_preload_result\",\"library\":\"littlefs\","
        "\"workload_seed\":1,\"cut_operation_index\":1,\"cut_kind\":\"program\",\"max_value_"
        "changes\":0,"
        "\"max_runs_per_case\":1,\"state_pruning\":true,\"retry_interrupted_update\":false,"
        "\"preload_before_update\":true,\"choose_completed_units\":false,\"resident_keys\":true,"
        "\"preload_collection\":false,\"program_settles_unstable_bits\":false,\"max_mixed_bytes\":"
        "0,"
        "\"max_erase_deviations\":0,\"hold_reads_until_released\":false,\"run_count\":1,"
        "\"pruned_run_count\":0,\"state_count\":0,\"violating_run_count\":0,"
        "\"first_violation_run\":0,\"complete\":true,\"violation_rule\":null,"
        "\"details\":\"no explored run violated an oracle rule\",\"choice_sequence\":[]}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* The interrupted erase writes the cut kind `erase` after the cut index, as one line. */
static void test_erase_cut_case_writes_the_cut_kind_erase_after_the_cut_index(void)
{
    const struct explore_case_result result = {
        .run_count = 2U,
        .pruned_run_count = 0U,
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
        .cut_operation_index = 105U,
        .cut_kind = EXPLORE_CUT_ERASE,
        .limits = {.max_value_changes = 2U, .max_runs_per_case = 4096U, .prune_states = false},
        .result = &result,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":2,\"record_type\":\"explore_result\",\"library\":\"littlefs\","
        "\"workload_seed\":7,\"cut_operation_index\":105,\"cut_kind\":\"erase\","
        "\"max_value_changes\":2,\"max_runs_per_case\":4096,\"state_pruning\":false,"
        "\"retry_interrupted_update\":false,\"preload_before_update\":false,"
        "\"choose_completed_units\":false,\"resident_keys\":false,\"preload_collection\":false,"
        "\"program_settles_unstable_bits\":false,\"max_mixed_bytes\":0,\"max_erase_deviations\":0,"
        "\"hold_reads_until_released\":false,\"run_count\":2,\"pruned_run_count\":0,"
        "\"state_count\":2,\"violating_run_count\":0,\"first_violation_run\":0,\"complete\":true,"
        "\"violation_rule\":null,\"details\":\"no explored run violated an oracle rule\","
        "\"choice_sequence\":[]}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A cut kind that names neither a torn program nor an erase is refused, and writes no bytes. */
static void test_unknown_cut_kind_writes_no_bytes(void)
{
    const struct explore_case_result result = {.complete = true};
    const struct explore_record record = {
        .library = "littlefs",
        .workload_seed = 7U,
        .cut_operation_index = 5U,
        /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
        .cut_kind = (enum explore_cut_kind)7,
        .limits = {.max_runs_per_case = 8U},
        .result = &result,
    };
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, explore_record_write(stream, &record));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_END));
    TEST_ASSERT_EQUAL_INT64(0, (int64_t)ftell(stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_erase_cut_case_writes_the_cut_kind_erase_after_the_cut_index);
    RUN_TEST(test_unknown_cut_kind_writes_no_bytes);
    RUN_TEST(test_collection_case_states_the_collection_switch_in_its_record);
    RUN_TEST(test_resident_case_states_the_resident_switch_in_its_record);
    RUN_TEST(test_case_without_violation_is_written_as_one_line_in_field_order);
    RUN_TEST(test_violating_case_carries_its_rule_details_and_choices);
    RUN_TEST(test_invalid_records_write_no_bytes);
    RUN_TEST(test_zero_cut_index_writes_no_bytes);
    RUN_TEST(test_choice_count_without_a_sequence_is_refused);
    RUN_TEST(test_cut_index_one_is_written);
    RUN_TEST(test_largest_seed_and_limits_are_written_in_full);
    RUN_TEST(test_record_with_each_new_switch_writes_its_value_in_version_two);
    RUN_TEST(test_read_only_stream_reports_io_error);
    RUN_TEST(test_retry_case_is_written_under_its_own_record_type);
    RUN_TEST(test_preload_case_is_written_under_its_own_record_type);
    RUN_TEST(test_units_case_is_written_under_its_own_record_type);
    RUN_TEST(test_units_preload_retry_case_puts_its_words_in_order);
    return UNITY_END();
}
