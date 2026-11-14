#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <littlefs_kv/scan_target.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zephyr_nvs_kv/scan_target.h>

#include "stream_checks.h"

/* LittleFS in 8 sectors of 256 bytes with 16-byte read and program units, the layout of the plain
 * campaign of the scan tests. Its update erases a sector, so its preload needs no filler put. */
static const struct scan_config plain_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

/* Zephyr NVS in 16 sectors of 4096 bytes with one-byte units, the layout of the preloaded scan
 * tests. Its resident-key and collection plans are reached on it, and not on the LittleFS layout.
 */
static const struct scan_config zephyr_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

void setUp(void)
{
}

void tearDown(void)
{
}

/* The uncut run of the plain campaign writes one line, the uncut record: no cut, no fault, no
 * violation, and the family flags of the campaign, all false. The summary counts the record and no
 * violation. */
static void test_uncut_record_of_the_plain_campaign_is_one_line_with_no_violation(void)
{
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    struct scan_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, scan_uncut_target(littlefs_scan_target(), &plain_config, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    expect_stream_text(
        stream,
        "{\"schema_version\":2,\"record_type\":\"scan_uncut_result\",\"library\":\"littlefs\","
        "\"workload_seed\":539365400,\"cut_operation_index\":null,\"fault_model\":\"none\","
        "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\"target operation completed "
        "without an interruption; update committed\",\"retry_interrupted_update\":false,"
        "\"preload_before_update\":false,\"choose_completed_units\":false,\"resident_keys\":false,"
        "\"preload_collection\":false}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* One row per family flag. Each row sets one flag alone, with the preload that resident keys and
 * the collection need, so a record that swaps two flags writes a different line. The rows of
 * resident keys and of the collection run on Zephyr NVS, where their plans are reached. */
struct family_flags_row {
    bool zephyr;
    bool retry;
    bool preload;
    bool units;
    bool resident_keys;
    bool collection;
    const char *expected_line;
};

static const struct family_flags_row family_flags_rows[] = {
    {.retry = true,
     .expected_line =
         "{\"schema_version\":2,\"record_type\":\"scan_uncut_result\",\"library\":\"littlefs\","
         "\"workload_seed\":539365400,\"cut_operation_index\":null,\"fault_model\":\"none\","
         "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\"target operation completed "
         "without an interruption; update committed\",\"retry_interrupted_update\":true,"
         "\"preload_before_update\":false,\"choose_completed_units\":false,\"resident_keys\":false,"
         "\"preload_collection\":false}\n"},
    {.preload = true,
     .expected_line =
         "{\"schema_version\":2,\"record_type\":\"scan_uncut_result\",\"library\":\"littlefs\","
         "\"workload_seed\":539365400,\"cut_operation_index\":null,\"fault_model\":\"none\","
         "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\"target operation completed "
         "without an interruption; update committed\",\"retry_interrupted_update\":false,"
         "\"preload_before_update\":true,\"choose_completed_units\":false,\"resident_keys\":false,"
         "\"preload_collection\":false}\n"},
    {.units = true,
     .expected_line =
         "{\"schema_version\":2,\"record_type\":\"scan_uncut_result\",\"library\":\"littlefs\","
         "\"workload_seed\":539365400,\"cut_operation_index\":null,\"fault_model\":\"none\","
         "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\"target operation completed "
         "without an interruption; update committed\",\"retry_interrupted_update\":false,"
         "\"preload_before_update\":false,\"choose_completed_units\":true,\"resident_keys\":false,"
         "\"preload_collection\":false}\n"},
    {.zephyr = true,
     .preload = true,
     .resident_keys = true,
     .expected_line =
         "{\"schema_version\":2,\"record_type\":\"scan_uncut_result\",\"library\":\"zephyr_nvs\","
         "\"workload_seed\":539365400,\"cut_operation_index\":null,\"fault_model\":\"none\","
         "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\"target operation completed "
         "without an interruption; update committed\",\"retry_interrupted_update\":false,"
         "\"preload_before_update\":true,\"choose_completed_units\":false,\"resident_keys\":true,"
         "\"preload_collection\":false}\n"},
    {.zephyr = true,
     .preload = true,
     .collection = true,
     .expected_line =
         "{\"schema_version\":2,\"record_type\":\"scan_uncut_result\",\"library\":\"zephyr_nvs\","
         "\"workload_seed\":539365400,\"cut_operation_index\":null,\"fault_model\":\"none\","
         "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\"target operation completed "
         "without an interruption; update committed\",\"retry_interrupted_update\":false,"
         "\"preload_before_update\":true,\"choose_completed_units\":false,\"resident_keys\":false,"
         "\"preload_collection\":true}\n"},
};

static void test_uncut_record_writes_each_family_flag_as_its_campaign_sets_it(void)
{
    for (size_t index = 0U; index < sizeof(family_flags_rows) / sizeof(family_flags_rows[0]);
         ++index) {
        const struct family_flags_row *row = &family_flags_rows[index];
        struct scan_config config = row->zephyr ? zephyr_config : plain_config;
        config.retry_interrupted_update = row->retry;
        config.preload_before_update = row->preload;
        config.choose_completed_units = row->units;
        config.resident_keys = row->resident_keys;
        config.preload_collection = row->collection;
        const struct scan_target *target =
            row->zephyr ? zephyr_nvs_scan_target() : littlefs_scan_target();
        FILE *stream = tmpfile();
        TEST_ASSERT_NOT_NULL(stream);
        struct scan_summary summary = {0};

        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_uncut_target(target, &config, stream, &summary));
        TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
        expect_stream_text(stream, row->expected_line);
        // cppcheck-suppress nullPointerOutOfResources
        TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_uncut_record_of_the_plain_campaign_is_one_line_with_no_violation);
    RUN_TEST(test_uncut_record_writes_each_family_flag_as_its_campaign_sets_it);
    return UNITY_END();
}
