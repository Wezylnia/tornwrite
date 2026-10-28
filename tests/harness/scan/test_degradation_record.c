/* Statuses that no test returns: NO_MEMORY from the record builder, an allocation failure in a host
 * module, and COUNTER_OVERFLOW, a 64-bit counter overflow that no record in the tests reaches. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <scan/degradation_campaign.h>
#include <scan/scan.h>
#include <unity.h>

#define PASS_DETAILS "recovered state matches a complete update state"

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

static void test_run_without_a_violation_is_written_as_one_line_in_field_order(void)
{
    const struct scan_deferred_result result = {.details = PASS_DETAILS,
                                                .completed_unit_count = 1U,
                                                .operations_after_checkpoint = 31U,
                                                .settled_byte_count = 13U};
    const struct scan_degradation_record record = {.library = "littlefs",
                                                   .workload_seed = 539365400U,
                                                   .cut_operation_index = 33U,
                                                   .read_value = 0U,
                                                   .result = &result};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_degradation_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"degradation_result\",\"library\":\"littlefs\","
        "\"workload_seed\":539365400,\"cut_operation_index\":33,\"read_value\":0,"
        "\"retry_interrupted_update\":false,\"preload_before_update\":false,"
        "\"completed_unit_count\":1,\"settled_byte_count\":13,\"operations_after_checkpoint\":31,"
        "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}"
        "\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* The read value 1 with both switches on and a violation: the rule and the details are written as
 * given, and the switches as true. */
static void test_violating_run_carries_its_rule_details_and_both_switches(void)
{
    const struct scan_deferred_result result = {.violation_rule = "mount_divergence",
                                                .details =
                                                    "second cold mount differs from the first",
                                                .completed_unit_count = 2U,
                                                .operations_after_checkpoint = 4U,
                                                .settled_byte_count = 3U};
    const struct scan_degradation_record record = {.library = "flashdb",
                                                   .workload_seed = 7U,
                                                   .cut_operation_index = 5U,
                                                   .read_value = 1U,
                                                   .retry_interrupted_update = true,
                                                   .preload_before_update = true,
                                                   .result = &result};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_degradation_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"degradation_result\",\"library\":\"flashdb\","
        "\"workload_seed\":7,\"cut_operation_index\":5,\"read_value\":1,"
        "\"retry_interrupted_update\":true,\"preload_before_update\":true,"
        "\"completed_unit_count\":2,\"settled_byte_count\":3,\"operations_after_checkpoint\":4,"
        "\"violation_rule\":\"mount_divergence\","
        "\"details\":\"second cold mount differs from the first\"}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* The retry switch alone, then the preload switch alone: each is written from its own field. */
static void test_each_switch_is_written_from_its_own_field(void)
{
    const struct scan_deferred_result result = {.details = PASS_DETAILS};
    struct scan_degradation_record record = {.library = "littlefs",
                                             .workload_seed = 1U,
                                             .cut_operation_index = 2U,
                                             .read_value = 0U,
                                             .retry_interrupted_update = true,
                                             .preload_before_update = false,
                                             .result = &result};
    FILE *retry_stream = tmpfile();
    FILE *preload_stream = tmpfile();
    TEST_ASSERT_NOT_NULL(retry_stream);
    TEST_ASSERT_NOT_NULL(preload_stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_degradation_record_write(retry_stream, &record));
    record.retry_interrupted_update = false;
    record.preload_before_update = true;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_degradation_record_write(preload_stream, &record));
    expect_stream_text(
        retry_stream,
        "{\"schema_version\":1,\"record_type\":\"degradation_result\",\"library\":\"littlefs\","
        "\"workload_seed\":1,\"cut_operation_index\":2,\"read_value\":0,"
        "\"retry_interrupted_update\":true,\"preload_before_update\":false,"
        "\"completed_unit_count\":0,\"settled_byte_count\":0,\"operations_after_checkpoint\":0,"
        "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}"
        "\n");
    expect_stream_text(
        preload_stream,
        "{\"schema_version\":1,\"record_type\":\"degradation_result\",\"library\":\"littlefs\","
        "\"workload_seed\":1,\"cut_operation_index\":2,\"read_value\":0,"
        "\"retry_interrupted_update\":false,\"preload_before_update\":true,"
        "\"completed_unit_count\":0,\"settled_byte_count\":0,\"operations_after_checkpoint\":0,"
        "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}"
        "\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(retry_stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(preload_stream));
}

/* The smallest cut index, 1, and the largest read value, 1, are valid. */
static void test_cut_index_one_and_read_value_one_are_written(void)
{
    const struct scan_deferred_result result = {.details = PASS_DETAILS};
    const struct scan_degradation_record record = {.library = "littlefs",
                                                   .workload_seed = 0U,
                                                   .cut_operation_index = 1U,
                                                   .read_value = 1U,
                                                   .result = &result};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_degradation_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"degradation_result\",\"library\":\"littlefs\","
        "\"workload_seed\":0,\"cut_operation_index\":1,\"read_value\":1,"
        "\"retry_interrupted_update\":false,\"preload_before_update\":false,"
        "\"completed_unit_count\":0,\"settled_byte_count\":0,\"operations_after_checkpoint\":0,"
        "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}"
        "\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_largest_counters_are_written_in_full(void)
{
    const struct scan_deferred_result result = {.details = PASS_DETAILS,
                                                .completed_unit_count = UINT64_MAX,
                                                .operations_after_checkpoint = UINT64_MAX,
                                                .settled_byte_count = UINT64_MAX};
    const struct scan_degradation_record record = {.library = "littlefs",
                                                   .workload_seed = UINT64_MAX,
                                                   .cut_operation_index = UINT64_MAX,
                                                   .read_value = 0U,
                                                   .result = &result};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_degradation_record_write(stream, &record));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"degradation_result\",\"library\":\"littlefs\","
        "\"workload_seed\":18446744073709551615,\"cut_operation_index\":18446744073709551615,"
        "\"read_value\":0,\"retry_interrupted_update\":false,\"preload_before_update\":false,"
        "\"completed_unit_count\":18446744073709551615,"
        "\"settled_byte_count\":18446744073709551615,"
        "\"operations_after_checkpoint\":18446744073709551615,"
        "\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}"
        "\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A missing library, a zero cut index, a read value of 2, a missing result, a result without
 * details, a NULL stream and a NULL record each write no byte. */
static void test_invalid_records_write_no_bytes(void)
{
    const struct scan_deferred_result result = {.details = PASS_DETAILS};
    const struct scan_deferred_result without_details = {0};
    const struct scan_degradation_record valid = {.library = "littlefs",
                                                  .workload_seed = 1U,
                                                  .cut_operation_index = 1U,
                                                  .read_value = 0U,
                                                  .result = &result};
    struct scan_degradation_record invalid = valid;
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    invalid.library = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_degradation_record_write(stream, &invalid));
    invalid = valid;
    invalid.cut_operation_index = 0U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_degradation_record_write(stream, &invalid));
    invalid = valid;
    invalid.read_value = 2U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_degradation_record_write(stream, &invalid));
    invalid = valid;
    invalid.result = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_degradation_record_write(stream, &invalid));
    invalid = valid;
    invalid.result = &without_details;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_degradation_record_write(stream, &invalid));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_degradation_record_write(NULL, &valid));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_degradation_record_write(stream, NULL));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0L, ftell(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_read_only_stream_reports_io_error(void)
{
    const struct scan_deferred_result result = {.details = PASS_DETAILS};
    const struct scan_degradation_record record = {.library = "littlefs",
                                                   .workload_seed = 1U,
                                                   .cut_operation_index = 1U,
                                                   .read_value = 0U,
                                                   .result = &result};
    FILE *stream = fopen("/dev/null", "r");
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_IO_ERROR, scan_degradation_record_write(stream, &record));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_run_without_a_violation_is_written_as_one_line_in_field_order);
    RUN_TEST(test_violating_run_carries_its_rule_details_and_both_switches);
    RUN_TEST(test_each_switch_is_written_from_its_own_field);
    RUN_TEST(test_cut_index_one_and_read_value_one_are_written);
    RUN_TEST(test_largest_counters_are_written_in_full);
    RUN_TEST(test_invalid_records_write_no_bytes);
    RUN_TEST(test_read_only_stream_reports_io_error);
    return UNITY_END();
}
