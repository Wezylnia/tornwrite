#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zephyr_nvs_kv/scan_target.h>

#include "stream_checks.h"

/* Zephyr NVS in 16 sectors of 4096 bytes with one-byte units, the layout of the preloaded scan
 * tests. Its resident-key and collection plans are reached on it, and not on the LittleFS layout.
 */
static const struct scan_config zephyr_preloaded_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .preload_before_update = true,
};

void setUp(void)
{
}

void tearDown(void)
{
}

/* A preloaded campaign with resident keys writes an uncut record that names the resident keys and
 * no collection. This is a bounded run, not a unit test: the resident plan is searched over
 * measured updates on Zephyr NVS, which takes seconds. */
static void test_uncut_record_names_resident_keys_of_a_preloaded_campaign(void)
{
    struct scan_config config = zephyr_preloaded_config;
    config.resident_keys = true;
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    struct scan_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_uncut_target(zephyr_nvs_scan_target(), &config, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    expect_stream_text(
        stream,
        "{\"schema_version\":2,\"record_type\":\"scan_uncut_result\",\"library\":\"zephyr_nvs\","
        "\"workload_seed\":539365400,\"cut_operation_index\":null,\"fault_model\":\"none\","
        "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\"target operation completed "
        "without an interruption; update committed\",\"retry_interrupted_update\":false,"
        "\"preload_before_update\":true,\"choose_completed_units\":false,\"resident_keys\":true,"
        "\"preload_collection\":false}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A preloaded campaign with the collection plan writes an uncut record that names the collection
 * and no resident keys. This is a bounded run: the collection plan on Zephyr NVS is searched up to
 * 2534 filler counts, each with a measured update. */
static void test_uncut_record_names_the_collection_of_a_preloaded_campaign(void)
{
    struct scan_config config = zephyr_preloaded_config;
    config.preload_collection = true;
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    struct scan_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_uncut_target(zephyr_nvs_scan_target(), &config, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    expect_stream_text(
        stream,
        "{\"schema_version\":2,\"record_type\":\"scan_uncut_result\",\"library\":\"zephyr_nvs\","
        "\"workload_seed\":539365400,\"cut_operation_index\":null,\"fault_model\":\"none\","
        "\"choice_sequence\":[],\"violation_rule\":null,\"details\":\"target operation completed "
        "without an interruption; update committed\",\"retry_interrupted_update\":false,"
        "\"preload_before_update\":true,\"choose_completed_units\":false,\"resident_keys\":false,"
        "\"preload_collection\":true}\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_uncut_record_names_resident_keys_of_a_preloaded_campaign);
    RUN_TEST(test_uncut_record_names_the_collection_of_a_preloaded_campaign);
    return UNITY_END();
}
