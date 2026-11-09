/* The comparison records as JSON Lines. Each record is written from literal fields and compared as
 * a whole line with the line that docs/record-schema.md defines.
 * NO_MEMORY and COUNTER_OVERFLOW of the writers are not reached: they need a failed host
 * allocation or a record text longer than SIZE_MAX bytes. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <comparison/comparison.h>
#include <scan/scan.h>

#include "unity.h"

#define LINE_CAPACITY 2048U

static FILE *stream;
static struct comparison_config config;

void setUp(void)
{
    memset(&config, 0, sizeof(config));
    config.geometry = (struct fsim_geometry){.sector_size_bytes = 4096U,
                                             .sector_count = 16U,
                                             .read_unit_bytes = 1U,
                                             .program_unit_bytes = 1U};
    config.workload_seed = 1234U;
    config.key_count = 24U;
    config.operation_count = 60U;
    config.restart_interval = 50U;
    stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
}

void tearDown(void)
{
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    stream = NULL;
}

/* Compares the only line of the stream with `expected`, which ends with LF. */
static void expect_line(const char *expected)
{
    char line[LINE_CAPACITY] = {0};

    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_NOT_NULL(fgets(line, sizeof(line), stream));
    TEST_ASSERT_EQUAL_STRING(expected, line);
}

void test_step_record_is_one_line_with_every_field_in_order(void)
{
    struct comparison_step step = {0};

    step.kind = COMPARISON_STEP_PUT;
    step.operation_index = 6U;
    step.status = KV_STATUS_OK;
    step.first_operation = 100U;
    step.work.flash.erase_count = 1U;
    step.work.flash.program_count = 2U;
    step.work.flash.program_bytes = 3U;
    step.work.flash.read_count = 4U;
    step.work.flash.read_bytes = 5U;
    step.work.operation_count = 6U;
    step.work.simulated_time_ns = 7U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_write_step_record(stream, "flashkv", &config, 7U, &step));
    expect_line("{\"schema_version\":1,\"record_type\":\"comparison_step\",\"library\":\"flashkv\","
                "\"workload_seed\":1234,\"step_index\":7,\"kind\":\"put\",\"operation_index\":6,"
                "\"status\":0,\"first_operation\":100,\"operation_count\":6,\"erase_count\":1,"
                "\"program_count\":2,\"program_bytes\":3,\"read_count\":4,\"read_bytes\":5,"
                "\"simulated_time_ns\":7}\n");
}

void test_recovery_record_of_a_cut_whose_probe_was_written(void)
{
    struct comparison_recovery cut = {0};

    cut.cut_position = 3U;
    cut.step_index = 9U;
    cut.cut_operation_index = 15U;
    cut.interrupted_operation_count = 2U;
    cut.interrupted_status = KV_STATUS_IO_ERROR;
    cut.mount_status = SCAN_STATUS_OK;
    cut.probed = true;
    cut.probe_status = KV_STATUS_OK;
    cut.recovery_work.operation_count = 20U;
    cut.recovery_work.flash.program_count = 1U;
    cut.recovery_work.flash.program_bytes = 2U;
    cut.recovery_work.flash.read_count = 3U;
    cut.recovery_work.flash.read_bytes = 4U;
    cut.recovery_work.simulated_time_ns = 5U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_write_recovery_record(stream, "flashkv", &config, &cut));
    expect_line("{\"schema_version\":1,\"record_type\":\"comparison_recovery\","
                "\"library\":\"flashkv\",\"workload_seed\":1234,\"cut_position\":3,"
                "\"step_index\":9,\"cut_operation_index\":15,"
                "\"interrupted_operation_count\":2,\"interrupted_status\":-5,"
                "\"mount_status\":0,\"probe_status\":0,\"recovery_operation_count\":20,"
                "\"recovery_erase_count\":0,\"recovery_program_count\":1,"
                "\"recovery_program_bytes\":2,\"recovery_read_count\":3,"
                "\"recovery_read_bytes\":4,\"recovery_simulated_time_ns\":5}\n");
}

void test_recovery_record_of_a_mount_that_failed_has_no_probe_status(void)
{
    struct comparison_recovery cut = {0};

    cut.cut_position = 1U;
    cut.interrupted_status = KV_STATUS_IO_ERROR;
    cut.mount_status = SCAN_STATUS_IO_ERROR;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_write_recovery_record(stream, "flashkv", &config, &cut));
    expect_line("{\"schema_version\":1,\"record_type\":\"comparison_recovery\","
                "\"library\":\"flashkv\",\"workload_seed\":1234,\"cut_position\":1,"
                "\"step_index\":0,\"cut_operation_index\":0,"
                "\"interrupted_operation_count\":0,\"interrupted_status\":-5,"
                "\"mount_status\":-4,\"probe_status\":null,\"recovery_operation_count\":0,"
                "\"recovery_erase_count\":0,\"recovery_program_count\":0,"
                "\"recovery_program_bytes\":0,\"recovery_read_count\":0,"
                "\"recovery_read_bytes\":0,\"recovery_simulated_time_ns\":0}\n");
}

void test_wear_record_gives_the_lifetime_from_the_most_worn_sector(void)
{
    struct comparison_wear wear = {0};

    config.operation_count = 2000U;
    config.profile.endurance_erases = 100000U;
    wear.sector_count = 16U;
    wear.endurance_erases = 100000U;
    wear.total_erase_count = 40U;
    wear.min_sector_erase_count = 2U;
    wear.max_sector_erase_count = 4U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_write_wear_record(stream, "flashkv", &config, &wear));
    expect_line("{\"schema_version\":1,\"record_type\":\"comparison_wear\",\"library\":\"flashkv\","
                "\"workload_seed\":1234,\"sector_count\":16,\"endurance_erases\":100000,"
                "\"total_erase_count\":40,\"min_sector_erase_count\":2,"
                "\"max_sector_erase_count\":4,\"lifetime_operations\":50000000}\n");
}

void test_wear_record_without_erases_has_null_lifetime(void)
{
    struct comparison_wear wear = {0};

    wear.sector_count = 16U;
    wear.endurance_erases = 100000U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_write_wear_record(stream, "flashkv", &config, &wear));
    expect_line("{\"schema_version\":1,\"record_type\":\"comparison_wear\",\"library\":\"flashkv\","
                "\"workload_seed\":1234,\"sector_count\":16,\"endurance_erases\":100000,"
                "\"total_erase_count\":0,\"min_sector_erase_count\":0,"
                "\"max_sector_erase_count\":0,\"lifetime_operations\":null}\n");
}

static void fill_run_totals(struct comparison_run *measured, uint64_t payload_bytes)
{
    measured->total.flash.erase_count = 3U;
    measured->total.flash.program_count = 4U;
    measured->total.flash.program_bytes = 5U;
    measured->total.flash.read_count = 6U;
    measured->total.flash.read_bytes = 7U;
    measured->total.operation_count = 8U;
    measured->total.simulated_time_ns = 9U;
    measured->restart_count = 1U;
    measured->refused_put_count = 2U;
    measured->payload_bytes = payload_bytes;
    measured->largest_put_work = (struct comparison_flash_work){1U, 2U, 3U, 4U, 5U};
    measured->largest_restart_work = (struct comparison_flash_work){0U, 0U, 0U, 6U, 0U};
    measured->latency[COMPARISON_STEP_GET] = (struct comparison_latency){1U, 2U, 3U, 4U};
    measured->latency[COMPARISON_STEP_PUT] = (struct comparison_latency){2U, 5U, 6U, 7U};
    measured->latency[COMPARISON_STEP_RESTART] = (struct comparison_latency){1U, 8U, 8U, 8U};
}

void test_run_record_gives_ratios_and_one_object_per_kind(void)
{
    struct comparison_run measured = {0};

    fill_run_totals(&measured, 40U);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_write_run_record(stream, "flashkv", &config, &measured));
    expect_line("{\"schema_version\":1,\"record_type\":\"comparison_run\",\"library\":\"flashkv\","
                "\"workload_seed\":1234,\"key_count\":24,\"operation_count\":60,"
                "\"restart_interval\":50,\"sector_size_bytes\":4096,\"sector_count\":16,"
                "\"program_unit_bytes\":1,\"flash_operation_count\":8,\"simulated_time_ns\":9,"
                "\"restart_count\":1,\"refused_put_count\":2,\"payload_bytes\":40,"
                "\"program_bytes\":5,\"erase_count\":3,\"write_amplification_milli\":125,"
                "\"erases_per_mib_payload_milli\":78643200,"
                "\"largest_put_work\":{\"erase_count\":1,\"program_count\":2,\"program_bytes\":3,"
                "\"read_count\":4,\"read_bytes\":5},"
                "\"largest_restart_work\":{\"erase_count\":0,\"program_count\":0,"
                "\"program_bytes\":0,\"read_count\":6,\"read_bytes\":0},"
                "\"latency\":{\"get\":{\"count\":1,\"mean_ns\":2,\"p99_ns\":3,\"worst_ns\":4},"
                "\"put\":{\"count\":2,\"mean_ns\":5,\"p99_ns\":6,\"worst_ns\":7},"
                "\"delete\":{\"count\":0,\"mean_ns\":0,\"p99_ns\":0,\"worst_ns\":0},"
                "\"restart\":{\"count\":1,\"mean_ns\":8,\"p99_ns\":8,\"worst_ns\":8}}}\n");
}

void test_run_record_without_payload_has_null_ratios(void)
{
    struct comparison_run measured = {0};

    fill_run_totals(&measured, 0U);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_write_run_record(stream, "flashkv", &config, &measured));
    expect_line("{\"schema_version\":1,\"record_type\":\"comparison_run\",\"library\":\"flashkv\","
                "\"workload_seed\":1234,\"key_count\":24,\"operation_count\":60,"
                "\"restart_interval\":50,\"sector_size_bytes\":4096,\"sector_count\":16,"
                "\"program_unit_bytes\":1,\"flash_operation_count\":8,\"simulated_time_ns\":9,"
                "\"restart_count\":1,\"refused_put_count\":2,\"payload_bytes\":0,"
                "\"program_bytes\":5,\"erase_count\":3,\"write_amplification_milli\":null,"
                "\"erases_per_mib_payload_milli\":null,"
                "\"largest_put_work\":{\"erase_count\":1,\"program_count\":2,\"program_bytes\":3,"
                "\"read_count\":4,\"read_bytes\":5},"
                "\"largest_restart_work\":{\"erase_count\":0,\"program_count\":0,"
                "\"program_bytes\":0,\"read_count\":6,\"read_bytes\":0},"
                "\"latency\":{\"get\":{\"count\":1,\"mean_ns\":2,\"p99_ns\":3,\"worst_ns\":4},"
                "\"put\":{\"count\":2,\"mean_ns\":5,\"p99_ns\":6,\"worst_ns\":7},"
                "\"delete\":{\"count\":0,\"mean_ns\":0,\"p99_ns\":0,\"worst_ns\":0},"
                "\"restart\":{\"count\":1,\"mean_ns\":8,\"p99_ns\":8,\"worst_ns\":8}}}\n");
}

void test_records_with_null_arguments_are_rejected_and_write_nothing(void)
{
    struct comparison_step step = {0};

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_step_record(NULL, "flashkv", &config, 0U, &step));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_step_record(stream, NULL, &config, 0U, &step));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_step_record(stream, "flashkv", NULL, 0U, &step));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_step_record(stream, "flashkv", &config, 0U, NULL));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT64(0, ftell(stream));
}

void test_capacity_record_gives_the_stop_status_and_the_usable_bytes(void)
{
    struct comparison_capacity capacity = {0};

    capacity.key_cap = 1024U;
    capacity.keys_stored = 32U;
    capacity.status_at_stop = KV_STATUS_NO_SPACE;
    capacity.key_limit = 32U;
    capacity.usable_bytes = 640U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_write_capacity_record(stream, "flashkv", &capacity));
    expect_line("{\"schema_version\":1,\"record_type\":\"comparison_capacity\","
                "\"library\":\"flashkv\",\"key_cap\":1024,\"keys_stored\":32,"
                "\"status_at_stop\":-4,\"key_limit\":32,\"key_bytes\":4,\"value_bytes\":16,"
                "\"usable_bytes\":640}\n");
}

void test_flashkv_bound_record_gives_the_bound_and_the_observed_worst_work(void)
{
    struct comparison_bound_row row = {0};

    row.bound = (struct comparison_flash_work){1U, 2U, 3U, 4U, 5U};
    row.bound_simulated_time_ns = 6U;
    row.observed_run = true;
    row.observed_worst = (struct comparison_flash_work){0U, 1U, 2U, 3U, 4U};
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_write_flashkv_bound_record(
                                                stream, "flashkv", &config, "write", &row));
    expect_line("{\"schema_version\":2,\"record_type\":\"comparison_flashkv_bound\","
                "\"library\":\"flashkv\",\"workload_seed\":1234,\"operation\":\"write\","
                "\"observed_run\":true,\"bound_erase_count\":1,\"bound_program_count\":2,"
                "\"bound_program_bytes\":3,\"bound_read_count\":4,\"bound_read_bytes\":5,"
                "\"bound_simulated_time_ns\":6,"
                "\"observed_erase_count\":0,\"observed_program_count\":1,"
                "\"observed_program_bytes\":2,\"observed_read_count\":3,"
                "\"observed_read_bytes\":4}\n");
}

void test_flashkv_bound_record_of_an_operation_not_run_has_null_observed_work(void)
{
    struct comparison_bound_row row = {0};

    row.observed_run = false;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_write_flashkv_bound_record(
                                                stream, "flashkv", &config, "close", &row));
    expect_line("{\"schema_version\":2,\"record_type\":\"comparison_flashkv_bound\","
                "\"library\":\"flashkv\",\"workload_seed\":1234,\"operation\":\"close\","
                "\"observed_run\":false,\"bound_erase_count\":0,\"bound_program_count\":0,"
                "\"bound_program_bytes\":0,\"bound_read_count\":0,\"bound_read_bytes\":0,"
                "\"bound_simulated_time_ns\":0,"
                "\"observed_erase_count\":null,\"observed_program_count\":null,"
                "\"observed_program_bytes\":null,\"observed_read_count\":null,"
                "\"observed_read_bytes\":null}\n");
}

/* Sets the seven fields of a work from consecutive values starting at `first`. */
static void set_work(struct comparison_work *work, uint64_t first)
{
    work->operation_count = first;
    work->flash.erase_count = first + 1U;
    work->flash.program_count = first + 2U;
    work->flash.program_bytes = first + 3U;
    work->flash.read_count = first + 4U;
    work->flash.read_bytes = first + 5U;
    work->simulated_time_ns = first + 6U;
}

void test_progress_record_of_interrupted_recoveries_whose_probe_was_written(void)
{
    struct comparison_recovery_progress progress = {0};

    progress.cut_position = 3U;
    progress.step_index = 9U;
    progress.cut_operation_index = 15U;
    progress.interruption_count = 4U;
    progress.budget_divisor = 2U;
    progress.budget_operation_count = 11U;
    progress.interrupted_count = 4U;
    progress.mount_status = SCAN_STATUS_OK;
    progress.probed = true;
    progress.probe_status = KV_STATUS_OK;
    set_work(&progress.reference_work, 20U);
    set_work(&progress.interrupted_work, 40U);
    set_work(&progress.interrupted_works[0], 30U);
    set_work(&progress.interrupted_works[1], 37U);
    set_work(&progress.interrupted_works[2], 44U);
    set_work(&progress.interrupted_works[3], 51U);
    set_work(&progress.final_work, 60U);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_write_recovery_progress_record(
                                                stream, "flashkv", &config, &progress));
    expect_line("{\"schema_version\":2,\"record_type\":\"comparison_recovery_progress\","
                "\"library\":\"flashkv\",\"workload_seed\":1234,\"cut_position\":3,"
                "\"step_index\":9,\"cut_operation_index\":15,\"interruption_count\":4,"
                "\"cut_kind\":\"clean\",\"budget_divisor\":2,\"budget_operation_count\":11,"
                "\"interrupted_count\":4,"
                "\"finished_within_budget\":false,\"mount_status\":0,\"probe_status\":0,"
                "\"reference_work\":{\"operation_count\":20,\"erase_count\":21,"
                "\"program_count\":22,\"program_bytes\":23,\"read_count\":24,\"read_bytes\":25,"
                "\"simulated_time_ns\":26},"
                "\"interrupted_work\":{\"operation_count\":40,\"erase_count\":41,"
                "\"program_count\":42,\"program_bytes\":43,\"read_count\":44,\"read_bytes\":45,"
                "\"simulated_time_ns\":46},"
                "\"interrupted_works\":["
                "{\"operation_count\":30,\"erase_count\":31,\"program_count\":32,"
                "\"program_bytes\":33,\"read_count\":34,\"read_bytes\":35,"
                "\"simulated_time_ns\":36},"
                "{\"operation_count\":37,\"erase_count\":38,\"program_count\":39,"
                "\"program_bytes\":40,\"read_count\":41,\"read_bytes\":42,"
                "\"simulated_time_ns\":43},"
                "{\"operation_count\":44,\"erase_count\":45,\"program_count\":46,"
                "\"program_bytes\":47,\"read_count\":48,\"read_bytes\":49,"
                "\"simulated_time_ns\":50},"
                "{\"operation_count\":51,\"erase_count\":52,\"program_count\":53,"
                "\"program_bytes\":54,\"read_count\":55,\"read_bytes\":56,"
                "\"simulated_time_ns\":57}],"
                "\"final_work\":{\"operation_count\":60,\"erase_count\":61,"
                "\"program_count\":62,\"program_bytes\":63,\"read_count\":64,\"read_bytes\":65,"
                "\"simulated_time_ns\":66}}\n");
}

void test_progress_record_of_a_recovery_within_the_budget_whose_mount_failed(void)
{
    struct comparison_recovery_progress progress = {0};

    progress.cut_position = 16U;
    progress.interruption_count = 2U;
    progress.budget_divisor = 1U;
    progress.budget_operation_count = 1U;
    progress.interrupted_count = 1U;
    progress.finished_within_budget = true;
    progress.mount_status = SCAN_STATUS_IO_ERROR;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, comparison_write_recovery_progress_record(
                                                stream, "flashkv", &config, &progress));
    expect_line("{\"schema_version\":2,\"record_type\":\"comparison_recovery_progress\","
                "\"library\":\"flashkv\",\"workload_seed\":1234,\"cut_position\":16,"
                "\"step_index\":0,\"cut_operation_index\":0,\"interruption_count\":2,"
                "\"cut_kind\":\"clean\",\"budget_divisor\":1,\"budget_operation_count\":1,"
                "\"interrupted_count\":1,"
                "\"finished_within_budget\":true,\"mount_status\":-4,\"probe_status\":null,"
                "\"reference_work\":{\"operation_count\":0,\"erase_count\":0,"
                "\"program_count\":0,\"program_bytes\":0,\"read_count\":0,\"read_bytes\":0,"
                "\"simulated_time_ns\":0},"
                "\"interrupted_work\":{\"operation_count\":0,\"erase_count\":0,"
                "\"program_count\":0,\"program_bytes\":0,\"read_count\":0,\"read_bytes\":0,"
                "\"simulated_time_ns\":0},"
                "\"interrupted_works\":[{\"operation_count\":0,\"erase_count\":0,"
                "\"program_count\":0,\"program_bytes\":0,\"read_count\":0,\"read_bytes\":0,"
                "\"simulated_time_ns\":0}],"
                "\"final_work\":{\"operation_count\":0,\"erase_count\":0,"
                "\"program_count\":0,\"program_bytes\":0,\"read_count\":0,\"read_bytes\":0,"
                "\"simulated_time_ns\":0}}\n");
}

void test_progress_record_with_null_arguments_is_rejected_and_writes_nothing(void)
{
    struct comparison_recovery_progress progress = {0};

    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT, comparison_write_recovery_progress_record(
                                                              NULL, "flashkv", &config, &progress));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_recovery_progress_record(stream, NULL, &config, &progress));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT, comparison_write_recovery_progress_record(
                                                              stream, "flashkv", NULL, &progress));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_recovery_progress_record(stream, "flashkv", &config, NULL));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT64(0, ftell(stream));
}

void test_progress_record_with_too_many_interrupted_recoveries_is_rejected(void)
{
    struct comparison_recovery_progress progress = {0};

    progress.interrupted_count = COMPARISON_PROGRESS_MAX_INTERRUPTIONS + 1U;
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_write_recovery_progress_record(stream, "flashkv", &config, &progress));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT64(0, ftell(stream));
}

void test_progress_record_to_a_read_only_stream_fails_with_an_io_error(void)
{
    struct comparison_recovery_progress progress = {0};
    FILE *read_only = fopen("/dev/null", "rb");

    TEST_ASSERT_NOT_NULL_MESSAGE(read_only, "the read-only stream cannot be opened");
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_IO_ERROR, comparison_write_recovery_progress_record(
                                                      read_only, "flashkv", &config, &progress));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(read_only));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_step_record_is_one_line_with_every_field_in_order);
    RUN_TEST(test_recovery_record_of_a_cut_whose_probe_was_written);
    RUN_TEST(test_recovery_record_of_a_mount_that_failed_has_no_probe_status);
    RUN_TEST(test_wear_record_gives_the_lifetime_from_the_most_worn_sector);
    RUN_TEST(test_wear_record_without_erases_has_null_lifetime);
    RUN_TEST(test_run_record_gives_ratios_and_one_object_per_kind);
    RUN_TEST(test_run_record_without_payload_has_null_ratios);
    RUN_TEST(test_records_with_null_arguments_are_rejected_and_write_nothing);
    RUN_TEST(test_capacity_record_gives_the_stop_status_and_the_usable_bytes);
    RUN_TEST(test_flashkv_bound_record_gives_the_bound_and_the_observed_worst_work);
    RUN_TEST(test_flashkv_bound_record_of_an_operation_not_run_has_null_observed_work);
    RUN_TEST(test_progress_record_of_interrupted_recoveries_whose_probe_was_written);
    RUN_TEST(test_progress_record_of_a_recovery_within_the_budget_whose_mount_failed);
    RUN_TEST(test_progress_record_with_null_arguments_is_rejected_and_writes_nothing);
    RUN_TEST(test_progress_record_with_too_many_interrupted_recoveries_is_rejected);
    RUN_TEST(test_progress_record_to_a_read_only_stream_fails_with_an_io_error);
    return UNITY_END();
}
