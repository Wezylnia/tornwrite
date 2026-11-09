/* The records of one seed of the standard workload, written by comparison_write_seed_records.
 * Writing the records twice gives identical bytes, and each kind of record appears as many times as
 * the run has steps, cut positions and flashkv bound rows. The progress records of one seed,
 * written by comparison_write_progress_records, equal the records of each cut position with 1, 2,
 * 4 and 8 interrupted recoveries and the budget divisor two, measured one at a time and written in
 * that order. */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <comparison/comparison.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashkv_kv/scan_target.h>
#include <flashsim/flashsim.h>

#include "unity.h"

/* The first seed of the standard workload, and the capacity of the output buffers. */
#define TEST_SEED            UINT64_C(0x4D2A7C91)
#define TEST_OUTPUT_CAPACITY (1U << 20U)

/* The steps of the standard workload: 2000 operations and a restart after each of the 39 multiples
 * of 50 below 2000. */
#define TEST_STEP_COUNT 2039U

/* The counts of interrupted recoveries within each cut position, and the records per seed. */
#define TEST_PROGRESS_COUNTS_PER_POSITION 4U
#define TEST_PROGRESS_RECORD_COUNT        64U

static struct comparison_config config;
static struct comparison_library library;
static struct comparison_run run;
static struct fsim_device *device;
static struct fkv_flash_port port;
static FILE *first;
static FILE *second;
static char first_bytes[TEST_OUTPUT_CAPACITY + 1U];
static char second_bytes[TEST_OUTPUT_CAPACITY + 1U];

void setUp(void)
{
    memset(&config, 0, sizeof(config));
    memset(&run, 0, sizeof(run));
    library.target = flashkv_scan_target();
    device = NULL;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_standard_config(&config, TEST_SEED));

    first = tmpfile();
    second = tmpfile();
    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_NOT_NULL(second);
}

void tearDown(void)
{
    comparison_run_destroy(&run);
    if (device != NULL) {
        fsim_device_destroy(device);
        device = NULL;
    }
    TEST_ASSERT_EQUAL_INT(0, fclose(first));
    TEST_ASSERT_EQUAL_INT(0, fclose(second));
}

/* Reads everything written to `stream` into `bytes` and returns its length. */
static size_t read_all(FILE *stream, char *bytes)
{
    size_t length = 0U;

    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    length = fread(bytes, 1U, TEST_OUTPUT_CAPACITY, stream);
    TEST_ASSERT_TRUE(feof(stream));
    bytes[length] = '\0';
    return length;
}

/* Counts the occurrences of `needle` in `text`. Each record holds its type and each operation name
 * once, so the count is the number of records of that type or operation. */
static size_t count_occurrences(const char *text, const char *needle)
{
    size_t count = 0U;
    const char *found = strstr(text, needle);

    while (found != NULL) {
        ++count;
        found = strstr(found + strlen(needle), needle);
    }
    return count;
}

static void write_records(FILE *stream, const struct fkv_flash_port *flash_port)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_write_seed_records(
                                                stream, "flashkv", &library, &config, flash_port));
}

static void create_flashkv_port(void)
{
    TEST_ASSERT_EQUAL(FSIM_STATUS_OK,
                      fsim_device_create(&config.geometry, &config.profile, &device));
    TEST_ASSERT_EQUAL(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &port));
}

void test_repeated_writes_of_one_seed_give_identical_bytes(void)
{
    size_t first_length = 0U;
    size_t second_length = 0U;

    create_flashkv_port();
    write_records(first, &port);
    write_records(second, &port);
    first_length = read_all(first, first_bytes);
    second_length = read_all(second, second_bytes);
    TEST_ASSERT_EQUAL_UINT64(first_length, second_length);
    TEST_ASSERT_EQUAL_MEMORY(first_bytes, second_bytes, first_length);
}

void test_flashkv_seed_writes_one_run_one_step_per_operation_and_restart_and_sixteen_cuts(void)
{
    create_flashkv_port();
    write_records(first, &port);
    read_all(first, first_bytes);
    TEST_ASSERT_EQUAL_UINT64(1U,
                             count_occurrences(first_bytes, "\"record_type\":\"comparison_run\""));
    TEST_ASSERT_EQUAL_UINT64(TEST_STEP_COUNT,
                             count_occurrences(first_bytes, "\"record_type\":\"comparison_step\""));
    TEST_ASSERT_EQUAL_UINT64(
        COMPARISON_CUT_POSITION_COUNT,
        count_occurrences(first_bytes, "\"record_type\":\"comparison_recovery\""));
    TEST_ASSERT_EQUAL_UINT64(1U,
                             count_occurrences(first_bytes, "\"record_type\":\"comparison_wear\""));
    TEST_ASSERT_EQUAL_UINT64(
        4U, count_occurrences(first_bytes, "\"record_type\":\"comparison_flashkv_bound\""));
    TEST_ASSERT_EQUAL_UINT64(1U, count_occurrences(first_bytes, "\"operation\":\"close\""));
}

void test_library_without_a_bound_writes_no_bound_records(void)
{
    write_records(first, NULL);
    read_all(first, first_bytes);
    TEST_ASSERT_EQUAL_UINT64(
        0U, count_occurrences(first_bytes, "\"record_type\":\"comparison_flashkv_bound\""));
    TEST_ASSERT_EQUAL_UINT64(TEST_STEP_COUNT,
                             count_occurrences(first_bytes, "\"record_type\":\"comparison_step\""));
}

void test_standard_config_is_the_comparison_flash_and_workload(void)
{
    struct comparison_config standard;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_standard_config(&standard, TEST_SEED));
    TEST_ASSERT_EQUAL_UINT64(4096U, standard.geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT64(16U, standard.geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT64(1U, standard.geometry.program_unit_bytes);
    TEST_ASSERT_EQUAL_UINT64(0U, standard.profile.program_page_bytes);
    TEST_ASSERT_EQUAL_UINT64(100000U, standard.profile.endurance_erases);
    TEST_ASSERT_EQUAL_UINT32(24U, standard.key_count);
    TEST_ASSERT_EQUAL_UINT32(2000U, standard.operation_count);
    TEST_ASSERT_EQUAL_UINT32(50U, standard.restart_interval);
    TEST_ASSERT_EQUAL_UINT64(TEST_SEED, standard.workload_seed);
}

void test_null_arguments_are_rejected(void)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_seed_records(NULL, "flashkv", &library, &config, NULL));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_seed_records(first, NULL, &library, &config, NULL));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_seed_records(first, "flashkv", NULL, &config, NULL));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_seed_records(first, "flashkv", &library, NULL, NULL));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_standard_config(NULL, TEST_SEED));
}

/* Writes to `stream` the progress record of each cut position with 1, 2, 4 and 8 interrupted
 * recoveries and the budget divisor `budget_divisor`, measured one at a time on the measured run.
 */
static void write_each_progress_record(FILE *stream, uint32_t budget_divisor)
{
    static const uint32_t counts[TEST_PROGRESS_COUNTS_PER_POSITION] = {1U, 2U, 4U, 8U};
    struct comparison_recovery_progress progress;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_run(&config, &library, &run));
    for (uint32_t position = 1U; position <= COMPARISON_CUT_POSITION_COUNT; ++position) {
        for (size_t index = 0U; index < TEST_PROGRESS_COUNTS_PER_POSITION; ++index) {
            TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_recovery_progress(
                                                        &config, &library, &run, position,
                                                        counts[index], budget_divisor, &progress));
            TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_write_recovery_progress_record(
                                                        stream, "flashkv", &config, &progress));
            TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_write_progress_oracle_record(
                                                        stream, "flashkv", &config, &progress));
        }
    }
}

void test_progress_records_are_each_cut_position_with_1_2_4_and_8_interruptions_in_order(void)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_write_progress_records(first, "flashkv", &library, &config, 2U));
    write_each_progress_record(second, 2U);
    read_all(first, first_bytes);
    read_all(second, second_bytes);
    TEST_ASSERT_EQUAL_STRING(second_bytes, first_bytes);
    TEST_ASSERT_EQUAL_UINT64(
        TEST_PROGRESS_RECORD_COUNT,
        count_occurrences(first_bytes, "\"record_type\":\"comparison_recovery_progress\""));
}

void test_progress_records_with_null_arguments_are_rejected(void)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_progress_records(NULL, "flashkv", &library, &config, 2U));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_progress_records(first, NULL, &library, &config, 2U));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_progress_records(first, "flashkv", NULL, &config, 2U));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_progress_records(first, "flashkv", &library, NULL, 2U));
    TEST_ASSERT_EQUAL_INT(0, fflush(first));
    TEST_ASSERT_EQUAL_INT64(0, ftell(first));
}

void test_progress_records_with_budget_divisor_three_are_measured_with_divisor_three(void)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_write_progress_records(first, "flashkv", &library, &config, 3U));
    write_each_progress_record(second, 3U);
    read_all(first, first_bytes);
    read_all(second, second_bytes);
    TEST_ASSERT_EQUAL_STRING(second_bytes, first_bytes);
    TEST_ASSERT_EQUAL_UINT64(TEST_PROGRESS_RECORD_COUNT,
                             count_occurrences(first_bytes, "\"budget_divisor\":3,"));
}

void test_progress_records_with_zero_budget_divisor_are_rejected(void)
{
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_progress_records(first, "flashkv", &library, &config, 0U));
    TEST_ASSERT_EQUAL_INT(0, fflush(first));
    TEST_ASSERT_EQUAL_INT64(0, ftell(first));
}

void test_progress_oracle_record_of_a_flashkv_cut_is_checked_and_names_no_rule(void)
{
    struct comparison_recovery_progress measured;

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_run(&config, &library, &run));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_measure_recovery_progress(
                                                &config, &library, &run, 1U, 1U, 2U, &measured));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_write_progress_oracle_record(
                                                first, "flashkv", &config, &measured));
    read_all(first, first_bytes);
    TEST_ASSERT_EQUAL_STRING(
        "{\"schema_version\":1,\"record_type\":\"comparison_progress_oracle\","
        "\"library\":\"flashkv\",\"workload_seed\":1294630033,\"cut_position\":1,"
        "\"interruption_count\":1,\"cut_kind\":\"clean\",\"checked\":true,\"rule\":\"none\","
        "\"store_status\":0,"
        "\"keys_checked\":24}\n",
        first_bytes);
}

/* A check whose store read failed writes the failed read's status and names the execution failure
 * as its rule, with no violation. The outcome is given directly, not measured. */
void test_progress_oracle_record_of_a_failed_read_names_oracle_execution_failed(void)
{
    struct comparison_recovery_progress outcome;

    memset(&outcome, 0, sizeof(outcome));
    outcome.cut_position = 1U;
    outcome.interruption_count = 1U;
    outcome.oracle.checked = true;
    outcome.oracle.execution_failed = true;
    outcome.oracle.rule = ORACLE_RULE_NONE;
    outcome.oracle.store_status = KV_STATUS_IO_ERROR;
    outcome.oracle.keys_checked = 24U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_write_progress_oracle_record(first, "flashkv", &config, &outcome));
    read_all(first, first_bytes);
    TEST_ASSERT_EQUAL_STRING(
        "{\"schema_version\":1,\"record_type\":\"comparison_progress_oracle\","
        "\"library\":\"flashkv\",\"workload_seed\":1294630033,\"cut_position\":1,"
        "\"interruption_count\":1,\"cut_kind\":\"clean\",\"checked\":true,"
        "\"rule\":\"oracle_execution_failed\","
        "\"store_status\":-5,\"keys_checked\":24}\n",
        first_bytes);
}

/* The outcome of a check of a torn cut is written with the cut kind torn, and its rule and status
 * are those of the check, as for a clean cut. */
void test_progress_oracle_record_of_a_torn_cut_names_the_cut_kind_torn(void)
{
    struct comparison_recovery_progress outcome;

    memset(&outcome, 0, sizeof(outcome));
    outcome.cut_position = 1U;
    outcome.interruption_count = 1U;
    outcome.cut_kind = COMPARISON_CUT_TORN;
    outcome.oracle.checked = true;
    outcome.oracle.rule = ORACLE_RULE_NONE;
    outcome.oracle.store_status = KV_STATUS_OK;
    outcome.oracle.keys_checked = 24U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_write_progress_oracle_record(first, "flashkv", &config, &outcome));
    read_all(first, first_bytes);
    TEST_ASSERT_EQUAL_STRING(
        "{\"schema_version\":1,\"record_type\":\"comparison_progress_oracle\","
        "\"library\":\"flashkv\",\"workload_seed\":1294630033,\"cut_position\":1,"
        "\"interruption_count\":1,\"cut_kind\":\"torn\",\"checked\":true,\"rule\":\"none\","
        "\"store_status\":0,\"keys_checked\":24}\n",
        first_bytes);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_repeated_writes_of_one_seed_give_identical_bytes);
    RUN_TEST(test_flashkv_seed_writes_one_run_one_step_per_operation_and_restart_and_sixteen_cuts);
    RUN_TEST(test_library_without_a_bound_writes_no_bound_records);
    RUN_TEST(test_standard_config_is_the_comparison_flash_and_workload);
    RUN_TEST(test_null_arguments_are_rejected);
    RUN_TEST(test_progress_records_are_each_cut_position_with_1_2_4_and_8_interruptions_in_order);
    RUN_TEST(test_progress_records_with_null_arguments_are_rejected);
    RUN_TEST(test_progress_records_with_budget_divisor_three_are_measured_with_divisor_three);
    RUN_TEST(test_progress_records_with_zero_budget_divisor_are_rejected);
    RUN_TEST(test_progress_oracle_record_of_a_flashkv_cut_is_checked_and_names_no_rule);
    RUN_TEST(test_progress_oracle_record_of_a_failed_read_names_oracle_execution_failed);
    RUN_TEST(test_progress_oracle_record_of_a_torn_cut_names_the_cut_kind_torn);
    return UNITY_END();
}
