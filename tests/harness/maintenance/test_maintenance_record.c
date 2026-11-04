/* The maintenance_result record: its fields and their order for an uninterrupted run and for a
 * sampled one, each fault model's name, the largest counters, the records that are refused, and a
 * stream that rejects the bytes.
 *
 * Statuses that no test returns: NO_MEMORY from the record builder, an allocation failure in a host
 * module, and COUNTER_OVERFLOW, a text too large for the builder that no record in the tests
 * reaches. */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <maintenance/record.h>
#include <unity.h>

void setUp(void)
{
}

void tearDown(void)
{
}

static const struct maintenance_config standard_config = {
    .geometry = {.sector_size_bytes = 4096U,
                 .sector_count = 16U,
                 .read_unit_bytes = 1U,
                 .program_unit_bytes = 1U},
    .workload_seed = 539365400U,
    .key_count = 24U,
    .operation_count = 300U,
    .mix = {{6U, 6U, 3U, 2U, 2U, 3U, 4U, 3U, 1U}}};

/* Distinct counts, so that a field written from the wrong array or the wrong position shows. */
static const struct maintenance_summary standard_summary = {
    .executed_count = {11U, 12U, 13U, 14U, 15U, 16U, 17U, 18U, 19U},
    .skipped_count = {21U, 22U, 23U, 24U, 25U, 26U, 27U, 28U, 29U},
    .refused_put_count = 31U,
    .refused_commit_count = 32U};

static void expect_stream_text(FILE *stream, const char *expected)
{
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));

    char actual[2048] = {0};
    const size_t read_count = fread(actual, 1U, sizeof(actual) - 1U, stream);
    TEST_ASSERT_EQUAL_UINT(strlen(expected), read_count);
    TEST_ASSERT_EQUAL_STRING(expected, actual);
}

static struct maintenance_record uninterrupted_record(void)
{
    return (struct maintenance_record){.library = "flashkv",
                                       .config = &standard_config,
                                       .summary = &standard_summary,
                                       .fault_model = MAINTENANCE_FAULT_NONE};
}

#define RUN_PREFIX                                                                                 \
    "{\"schema_version\":1,\"record_type\":\"maintenance_result\",\"library\":\"flashkv\","        \
    "\"sector_size_bytes\":4096,\"sector_count\":16,\"read_unit_bytes\":1,"                        \
    "\"program_unit_bytes\":1,"                                                                    \
    "\"workload_seed\":539365400,\"key_count\":24,\"operation_count\":300,"                        \
    "\"weights\":{\"get\":6,\"put\":6,\"delete\":3,\"restart\":2,\"collect\":2,"                   \
    "\"snapshot_check\":3,\"transaction_begin\":4,\"transaction_commit\":3,"                       \
    "\"transaction_abort\":1},"                                                                    \
    "\"executed_count\":{\"get\":11,\"put\":12,\"delete\":13,\"restart\":14,\"collect\":15,"       \
    "\"snapshot_check\":16,\"transaction_begin\":17,\"transaction_commit\":18,"                    \
    "\"transaction_abort\":19},"                                                                   \
    "\"skipped_count\":{\"get\":21,\"put\":22,\"delete\":23,\"restart\":24,\"collect\":25,"        \
    "\"snapshot_check\":26,\"transaction_begin\":27,\"transaction_commit\":28,"                    \
    "\"transaction_abort\":29},"                                                                   \
    "\"refused_put_count\":31,\"refused_commit_count\":32,"

/* The geometry of the configuration is written after the library, with each field from its own
 * member: the four values differ, so a field drawn from another member shows. The record then
 * names the flash that a replay needs. */
static void test_the_geometry_of_the_configuration_is_written_after_the_library(void)
{
    struct maintenance_config config = standard_config;
    struct maintenance_record record = uninterrupted_record();
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    config.geometry = (struct fsim_geometry){.sector_size_bytes = 512U,
                                             .sector_count = 6U,
                                             .read_unit_bytes = 4U,
                                             .program_unit_bytes = 8U};
    record.config = &config;
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_STATUS_OK, maintenance_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"maintenance_result\",\"library\":\"flashkv\","
        "\"sector_size_bytes\":512,\"sector_count\":6,\"read_unit_bytes\":4,"
        "\"program_unit_bytes\":8,"
        "\"workload_seed\":539365400,\"key_count\":24,\"operation_count\":300,"
        "\"weights\":{\"get\":6,\"put\":6,\"delete\":3,\"restart\":2,\"collect\":2,"
        "\"snapshot_check\":3,\"transaction_begin\":4,\"transaction_commit\":3,"
        "\"transaction_abort\":1},"
        "\"executed_count\":{\"get\":11,\"put\":12,\"delete\":13,\"restart\":14,\"collect\":15,"
        "\"snapshot_check\":16,\"transaction_begin\":17,\"transaction_commit\":18,"
        "\"transaction_abort\":19},"
        "\"skipped_count\":{\"get\":21,\"put\":22,\"delete\":23,\"restart\":24,\"collect\":25,"
        "\"snapshot_check\":26,\"transaction_begin\":27,\"transaction_commit\":28,"
        "\"transaction_abort\":29},"
        "\"refused_put_count\":31,\"refused_commit_count\":32,"
        "\"fault_model\":\"none\",\"cut_operation_index\":null,"
        "\"interrupted_operation\":null,\"choice_sequence\":[],"
        "\"violation_rule\":null,\"violation_operation\":null,"
        "\"details\":\"no oracle rule was violated\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A preloaded run writes its preload count after its operation count. A run without a preload
 * writes no such field, as the field-order test below shows. */
static void test_a_preloaded_configuration_writes_its_preload_count_after_the_operations(void)
{
    struct maintenance_config config = standard_config;
    struct maintenance_record record = uninterrupted_record();
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    config.preload_key_count = 12U;
    record.config = &config;
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_STATUS_OK, maintenance_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"maintenance_result\",\"library\":\"flashkv\","
        "\"sector_size_bytes\":4096,\"sector_count\":16,\"read_unit_bytes\":1,"
        "\"program_unit_bytes\":1,"
        "\"workload_seed\":539365400,\"key_count\":24,\"operation_count\":300,"
        "\"preload_key_count\":12,"
        "\"weights\":{\"get\":6,\"put\":6,\"delete\":3,\"restart\":2,\"collect\":2,"
        "\"snapshot_check\":3,\"transaction_begin\":4,\"transaction_commit\":3,"
        "\"transaction_abort\":1},"
        "\"executed_count\":{\"get\":11,\"put\":12,\"delete\":13,\"restart\":14,\"collect\":15,"
        "\"snapshot_check\":16,\"transaction_begin\":17,\"transaction_commit\":18,"
        "\"transaction_abort\":19},"
        "\"skipped_count\":{\"get\":21,\"put\":22,\"delete\":23,\"restart\":24,\"collect\":25,"
        "\"snapshot_check\":26,\"transaction_begin\":27,\"transaction_commit\":28,"
        "\"transaction_abort\":29},"
        "\"refused_put_count\":31,\"refused_commit_count\":32,"
        "\"fault_model\":\"none\",\"cut_operation_index\":null,"
        "\"interrupted_operation\":null,\"choice_sequence\":[],"
        "\"violation_rule\":null,\"violation_operation\":null,"
        "\"details\":\"no oracle rule was violated\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_uninterrupted_run_without_a_violation_is_written_in_field_order(void)
{
    const struct maintenance_record record = uninterrupted_record();
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(MAINTENANCE_STATUS_OK, maintenance_record_write(stream, &record));
    expect_stream_text(stream, RUN_PREFIX "\"fault_model\":\"none\",\"cut_operation_index\":null,"
                                          "\"interrupted_operation\":null,\"choice_sequence\":[],"
                                          "\"violation_rule\":null,\"violation_operation\":null,"
                                          "\"details\":\"no oracle rule was violated\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A violated rule is written with the operation whose check failed and the module's explanation. */
static void test_uninterrupted_run_with_a_violation_carries_its_rule_operation_and_details(void)
{
    struct maintenance_record record = uninterrupted_record();
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    record.violation = (struct maintenance_violation){
        "snapshot_mismatch", 16U, "a snapshot read differs from the model at the take"};
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_STATUS_OK, maintenance_record_write(stream, &record));
    expect_stream_text(stream, RUN_PREFIX
                       "\"fault_model\":\"none\",\"cut_operation_index\":null,"
                       "\"interrupted_operation\":null,\"choice_sequence\":[],"
                       "\"violation_rule\":\"snapshot_mismatch\",\"violation_operation\":16,"
                       "\"details\":\"a snapshot read differs from the model at the take\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A sampled run: the fault model, the cut, the interrupted operation and the choices, with no
 * violation and the details that its caller gives. */
static void test_sampled_run_carries_its_cut_interrupted_operation_and_choices(void)
{
    struct maintenance_record record = uninterrupted_record();
    static const uint32_t choices[] = {7U, 1U, 0U};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    record.fault_model = MAINTENANCE_FAULT_TORN_PROGRAM;
    record.cut_operation_index = 33U;
    record.interrupted_operation = 5U;
    record.choices = choices;
    record.choice_count = 3U;
    record.violation.details = "recovered state matches the state before or after";
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_STATUS_OK, maintenance_record_write(stream, &record));
    expect_stream_text(stream, RUN_PREFIX
                       "\"fault_model\":\"torn_program\",\"cut_operation_index\":33,"
                       "\"interrupted_operation\":5,\"choice_sequence\":[7,1,0],"
                       "\"violation_rule\":null,\"violation_operation\":null,"
                       "\"details\":\"recovered state matches the state before or after\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A sampled run that violates a rule: the violation has no operation of its own, because the
 * interrupted operation names it. */
static void test_sampled_violation_is_written_with_a_null_violation_operation(void)
{
    struct maintenance_record record = uninterrupted_record();
    static const uint32_t choices[] = {2U};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    record.fault_model = MAINTENANCE_FAULT_CLEAN_CUT;
    record.cut_operation_index = 1U;
    record.interrupted_operation = 1U;
    record.choices = choices;
    record.choice_count = 1U;
    record.violation.rule = "transaction_partial";
    record.violation.details = "the commit left a part of the transaction";
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_STATUS_OK, maintenance_record_write(stream, &record));
    expect_stream_text(stream, RUN_PREFIX
                       "\"fault_model\":\"clean_cut\",\"cut_operation_index\":1,"
                       "\"interrupted_operation\":1,\"choice_sequence\":[2],"
                       "\"violation_rule\":\"transaction_partial\",\"violation_operation\":null,"
                       "\"details\":\"the commit left a part of the transaction\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_torn_erase_is_written_by_its_name(void)
{
    struct maintenance_record record = uninterrupted_record();
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    record.fault_model = MAINTENANCE_FAULT_TORN_ERASE;
    record.cut_operation_index = 2U;
    record.interrupted_operation = 3U;
    record.violation.details = "pass";
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_STATUS_OK, maintenance_record_write(stream, &record));
    expect_stream_text(stream,
                       RUN_PREFIX "\"fault_model\":\"torn_erase\",\"cut_operation_index\":2,"
                                  "\"interrupted_operation\":3,\"choice_sequence\":[],"
                                  "\"violation_rule\":null,\"violation_operation\":null,"
                                  "\"details\":\"pass\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_largest_counters_and_seed_are_written_in_full(void)
{
    struct maintenance_config config = standard_config;
    struct maintenance_summary summary = {
        .executed_count = {UINT64_MAX, 0U, 0U, 0U, 0U, 0U, 0U, 0U, UINT64_MAX},
        .skipped_count = {0U, UINT64_MAX, 0U, 0U, 0U, 0U, 0U, UINT64_MAX, 0U},
        .refused_put_count = UINT64_MAX,
        .refused_commit_count = UINT64_MAX};
    struct maintenance_record record = uninterrupted_record();
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    config.geometry = (struct fsim_geometry){.sector_size_bytes = UINT32_MAX,
                                             .sector_count = UINT32_MAX,
                                             .read_unit_bytes = UINT32_MAX,
                                             .program_unit_bytes = UINT32_MAX};
    config.workload_seed = UINT64_MAX;
    config.key_count = UINT32_MAX;
    config.operation_count = UINT32_MAX;
    config.mix.weights[0] = UINT32_MAX;
    record.config = &config;
    record.summary = &summary;
    record.fault_model = MAINTENANCE_FAULT_CLEAN_CUT;
    record.cut_operation_index = UINT64_MAX;
    record.interrupted_operation = UINT64_MAX;
    record.violation.rule = "ghost_value";
    record.violation.details = "d";
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_STATUS_OK, maintenance_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"maintenance_result\",\"library\":\"flashkv\","
        "\"sector_size_bytes\":4294967295,\"sector_count\":4294967295,"
        "\"read_unit_bytes\":4294967295,\"program_unit_bytes\":4294967295,"
        "\"workload_seed\":18446744073709551615,\"key_count\":4294967295,"
        "\"operation_count\":4294967295,"
        "\"weights\":{\"get\":4294967295,\"put\":6,\"delete\":3,\"restart\":2,\"collect\":2,"
        "\"snapshot_check\":3,\"transaction_begin\":4,\"transaction_commit\":3,"
        "\"transaction_abort\":1},"
        "\"executed_count\":{\"get\":18446744073709551615,\"put\":0,\"delete\":0,\"restart\":0,"
        "\"collect\":0,\"snapshot_check\":0,\"transaction_begin\":0,\"transaction_commit\":0,"
        "\"transaction_abort\":18446744073709551615},"
        "\"skipped_count\":{\"get\":0,\"put\":18446744073709551615,\"delete\":0,\"restart\":0,"
        "\"collect\":0,\"snapshot_check\":0,\"transaction_begin\":0,"
        "\"transaction_commit\":18446744073709551615,\"transaction_abort\":0},"
        "\"refused_put_count\":18446744073709551615,"
        "\"refused_commit_count\":18446744073709551615,"
        "\"fault_model\":\"clean_cut\",\"cut_operation_index\":18446744073709551615,"
        "\"interrupted_operation\":18446744073709551615,\"choice_sequence\":[],"
        "\"violation_rule\":\"ghost_value\",\"violation_operation\":null,\"details\":\"d\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void expect_refused(FILE *stream, const struct maintenance_record *record)
{
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                          maintenance_record_write(stream, record));
}

static void expect_nothing_written(FILE *stream)
{
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0L, ftell(stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* NULL inputs, a missing library, config or summary, and a fault model outside the enum each write
 * no byte. */
static void test_records_with_a_missing_part_write_no_bytes(void)
{
    const struct maintenance_record valid = uninterrupted_record();
    struct maintenance_record invalid = valid;
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    invalid.library = NULL;
    expect_refused(stream, &invalid);
    invalid = valid;
    invalid.config = NULL;
    expect_refused(stream, &invalid);
    invalid = valid;
    invalid.summary = NULL;
    expect_refused(stream, &invalid);
    invalid = valid;
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    invalid.fault_model = (enum maintenance_fault_model)4;
    invalid.cut_operation_index = 1U;
    invalid.interrupted_operation = 1U;
    expect_refused(stream, &invalid);
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                          maintenance_record_write(NULL, &valid));
    TEST_ASSERT_EQUAL_INT(MAINTENANCE_STATUS_INVALID_ARGUMENT,
                          maintenance_record_write(stream, NULL));
    expect_nothing_written(stream);
}

/* A cut without a cut index or without an interrupted operation, an uninterrupted run with a cut
 * index, an interrupted operation or choices, a choice count without a sequence, a violation
 * operation without a rule, and a rule without details each write no byte. */
static void test_inconsistent_records_write_no_bytes(void)
{
    static const uint32_t choices[] = {1U};
    const struct maintenance_record valid = uninterrupted_record();
    struct maintenance_record invalid = valid;
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    invalid.fault_model = MAINTENANCE_FAULT_CLEAN_CUT;
    invalid.interrupted_operation = 1U;
    expect_refused(stream, &invalid);
    invalid = valid;
    invalid.fault_model = MAINTENANCE_FAULT_CLEAN_CUT;
    invalid.cut_operation_index = 1U;
    expect_refused(stream, &invalid);
    invalid = valid;
    invalid.cut_operation_index = 1U;
    expect_refused(stream, &invalid);
    invalid = valid;
    invalid.interrupted_operation = 1U;
    expect_refused(stream, &invalid);
    invalid = valid;
    invalid.choices = choices;
    invalid.choice_count = 1U;
    expect_refused(stream, &invalid);
    invalid = valid;
    invalid.fault_model = MAINTENANCE_FAULT_TORN_ERASE;
    invalid.cut_operation_index = 1U;
    invalid.interrupted_operation = 1U;
    invalid.choice_count = 1U;
    expect_refused(stream, &invalid);
    invalid = valid;
    invalid.violation.operation = 1U;
    expect_refused(stream, &invalid);
    invalid = valid;
    invalid.violation.rule = "ghost_value";
    expect_refused(stream, &invalid);
    expect_nothing_written(stream);
}

static void test_read_only_stream_reports_io_error(void)
{
    const struct maintenance_record record = uninterrupted_record();
    FILE *stream = fopen("/dev/null", "r");
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(MAINTENANCE_STATUS_IO_ERROR, maintenance_record_write(stream, &record));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_geometry_of_the_configuration_is_written_after_the_library);
    RUN_TEST(test_a_preloaded_configuration_writes_its_preload_count_after_the_operations);
    RUN_TEST(test_uninterrupted_run_without_a_violation_is_written_in_field_order);
    RUN_TEST(test_uninterrupted_run_with_a_violation_carries_its_rule_operation_and_details);
    RUN_TEST(test_sampled_run_carries_its_cut_interrupted_operation_and_choices);
    RUN_TEST(test_sampled_violation_is_written_with_a_null_violation_operation);
    RUN_TEST(test_torn_erase_is_written_by_its_name);
    RUN_TEST(test_largest_counters_and_seed_are_written_in_full);
    RUN_TEST(test_records_with_a_missing_part_write_no_bytes);
    RUN_TEST(test_inconsistent_records_write_no_bytes);
    RUN_TEST(test_read_only_stream_reports_io_error);
    return UNITY_END();
}
