#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <esp_idf_nvs_kv/scan_target.h>
#include <flashdb_kv/scan_target.h>
#include <flashkv_kv/scan_target.h>
#include <littlefs_kv/scan_target.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <spiffs_kv/scan_target.h>
#include <unity.h>
#include <zephyr_nvs_kv/scan_target.h>
#include <zms_kv/scan_target.h>

#include "scan_internal.h"

/* An erase that reclaims a sector holding programmed bytes is a collection. Each test measures the
 * uninterrupted update of one store under the plan count of its preload, and asserts the exact
 * number of erases, which of them are collections, and the operation and sector of each. Operation
 * numbers count from 1, in the order of the update. The sector size is 4096 bytes. The observer
 * tests at the end drive the flash observer of scan_measure_update on a device of the same
 * geometry. */

/* 16 sectors of 4096 bytes with 1-byte read and program units, seed 0x20261018, as in the preload
 * counts of docs/scan-campaign.md. */
static const struct scan_config collection_config = {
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

/* Plans the preload of `target` and measures its uninterrupted update at the plan count. The caller
 * frees the operations of the returned trace. */
static struct scan_update_trace measure_planned_update(const struct scan_target *target)
{
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(target, &collection_config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    struct scan_campaign campaign = {
        .target = target,
        .geometry = collection_config.flash_geometry,
        .erase_starts_with_pre_program = false,
        .retry_interrupted_update = false,
        .filler_put_count = plan.filler_put_count,
        .preload_before_update = true,
        .resident_keys = false,
    };
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_measure_update(&campaign, collection_config.workload_seed, &trace));
    return trace;
}

/* Returns the number of erases in `trace`. */
static size_t count_erases(const struct scan_update_trace *trace)
{
    size_t count = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].kind == FSIM_TRACE_OPERATION_ERASE) {
            ++count;
        }
    }
    return count;
}

/* Returns the number of erases in `trace` that reclaim a sector holding programmed bytes. */
static size_t count_collection_erases(const struct scan_update_trace *trace)
{
    size_t count = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].erases_programmed_sector) {
            ++count;
        }
    }
    return count;
}

/* Returns the number of programs that reach `sector` among the operations before operation
 * `number`, counted from the last erase of the sector. */
static size_t count_programs_into_sector_before(const struct scan_update_trace *trace,
                                                size_t sector, size_t number)
{
    const size_t sector_size = collection_config.flash_geometry.sector_size_bytes;
    size_t count = 0U;
    for (size_t index = 0U; index + 1U < number; ++index) {
        const struct scan_update_operation *operation = &trace->operations[index];
        const size_t first_sector = (size_t)(operation->address_bytes / sector_size);
        const size_t last_sector =
            (size_t)((operation->address_bytes + operation->length_bytes - 1U) / sector_size);
        if (operation->kind == FSIM_TRACE_OPERATION_ERASE && first_sector == sector) {
            count = 0U;
        } else if (operation->kind == FSIM_TRACE_OPERATION_PROGRAM && first_sector <= sector &&
                   sector <= last_sector) {
            ++count;
        }
    }
    return count;
}

/* Asserts that operation `number` of `trace` erases `sector`, and that it is a collection exactly
 * when `collection` is true. */
static void expect_erase_operation(const struct scan_update_trace *trace, size_t number,
                                   size_t sector, bool collection)
{
    if (number > trace->count) {
        TEST_FAIL_MESSAGE("operation number past the update");
    }
    const struct scan_update_operation *operation = &trace->operations[number - 1U];
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_ERASE, operation->kind);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)sector * collection_config.flash_geometry.sector_size_bytes,
                             operation->address_bytes);
    TEST_ASSERT_EQUAL_INT(collection ? 1 : 0, operation->erases_programmed_sector ? 1 : 0);
}

/* Asserts that operation `number` of `trace` programs at an address in `sector`. */
static void expect_program_operation(const struct scan_update_trace *trace, size_t number,
                                     size_t sector)
{
    if (number > trace->count) {
        TEST_FAIL_MESSAGE("operation number past the update");
    }
    const struct scan_update_operation *operation = &trace->operations[number - 1U];
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_PROGRAM, operation->kind);
    TEST_ASSERT_EQUAL_UINT64(sector, operation->address_bytes /
                                         collection_config.flash_geometry.sector_size_bytes);
}

/* LittleFS: its one erase, at operation 4881, erases sector 0. The preload programmed sector 0, and
 * no program of the update reaches it before the erase, so the erase reclaims preloaded bytes. */
static void test_littlefs_preloaded_update_erases_a_sector_holding_preloaded_bytes(void)
{
    struct scan_update_trace trace = measure_planned_update(littlefs_scan_target());
    TEST_ASSERT_EQUAL_UINT64(1U, count_erases(&trace));
    TEST_ASSERT_EQUAL_UINT64(1U, count_collection_erases(&trace));
    expect_erase_operation(&trace, 4881U, 0U, true);
    TEST_ASSERT_EQUAL_UINT64(0U, count_programs_into_sector_before(&trace, 0U, 4881U));
    free(trace.operations);
}

/* ESP-IDF NVS: its one erase, at operation 10, erases sector 1. Operation 9 programs sector 1
 * inside the update, and no other program reaches sector 1 before the erase. */
static void test_esp_idf_nvs_update_erases_the_sector_its_program_wrote(void)
{
    struct scan_update_trace trace = measure_planned_update(esp_idf_nvs_scan_target());
    TEST_ASSERT_EQUAL_UINT64(1U, count_erases(&trace));
    TEST_ASSERT_EQUAL_UINT64(1U, count_collection_erases(&trace));
    expect_program_operation(&trace, 9U, 1U);
    expect_erase_operation(&trace, 10U, 1U, true);
    TEST_ASSERT_EQUAL_UINT64(1U, count_programs_into_sector_before(&trace, 1U, 10U));
    free(trace.operations);
}

/* FlashDB: its one erase, at operation 5111, erases sector 0. Three programs reach sector 0 inside
 * the update before the erase, the last at operation 4781. */
static void test_flashdb_update_erases_the_sector_its_programs_wrote(void)
{
    struct scan_update_trace trace = measure_planned_update(flashdb_scan_target());
    TEST_ASSERT_EQUAL_UINT64(1U, count_erases(&trace));
    TEST_ASSERT_EQUAL_UINT64(1U, count_collection_erases(&trace));
    expect_program_operation(&trace, 4781U, 0U);
    expect_erase_operation(&trace, 5111U, 0U, true);
    TEST_ASSERT_EQUAL_UINT64(3U, count_programs_into_sector_before(&trace, 0U, 5111U));
    free(trace.operations);
}

/* SPIFFS: its one erase, at operation 113, erases sector 1. The preload programmed sector 1, and no
 * program of the update reaches it before the erase. */
static void test_spiffs_preloaded_update_erases_a_sector_holding_preloaded_bytes(void)
{
    struct scan_update_trace trace = measure_planned_update(spiffs_scan_target());
    TEST_ASSERT_EQUAL_UINT64(1U, count_erases(&trace));
    TEST_ASSERT_EQUAL_UINT64(1U, count_collection_erases(&trace));
    expect_erase_operation(&trace, 113U, 1U, true);
    TEST_ASSERT_EQUAL_UINT64(0U, count_programs_into_sector_before(&trace, 1U, 113U));
    free(trace.operations);
}

/* flashkv: its one erase, at operation 1, erases sector 1. The preload left sector 1 blank, and the
 * update programs nothing before the erase, so the update erases only a blank sector. */
static void test_flashkv_update_erases_only_a_blank_sector(void)
{
    struct scan_update_trace trace = measure_planned_update(flashkv_scan_target());
    TEST_ASSERT_EQUAL_UINT64(1U, count_erases(&trace));
    TEST_ASSERT_EQUAL_UINT64(0U, count_collection_erases(&trace));
    expect_erase_operation(&trace, 1U, 1U, false);
    free(trace.operations);
}

/* ZMS: its two erases, at operations 5 and 141, erase sectors 1 and 2. Both sectors are blank when
 * they are erased, so the update erases only blank sectors. */
static void test_zms_update_erases_only_blank_sectors(void)
{
    struct scan_update_trace trace = measure_planned_update(zms_scan_target());
    TEST_ASSERT_EQUAL_UINT64(2U, count_erases(&trace));
    TEST_ASSERT_EQUAL_UINT64(0U, count_collection_erases(&trace));
    expect_erase_operation(&trace, 5U, 1U, false);
    expect_erase_operation(&trace, 141U, 2U, false);
    free(trace.operations);
}

/* Zephyr NVS: its one erase, at operation 175, erases sector 2, which is blank when it is erased.
 */
static void test_zephyr_nvs_update_erases_only_a_blank_sector(void)
{
    struct scan_update_trace trace = measure_planned_update(zephyr_nvs_scan_target());
    TEST_ASSERT_EQUAL_UINT64(1U, count_erases(&trace));
    TEST_ASSERT_EQUAL_UINT64(0U, count_collection_erases(&trace));
    expect_erase_operation(&trace, 175U, 2U, false);
    free(trace.operations);
}

/* A device of the collection geometry with the flash observer of scan_measure_update attached. The
 * observer's trace and sector states are owned here. */
struct observed_device {
    struct fsim_device *device;
    struct scan_update_trace trace;
    bool sector_holds_programmed[16];
    struct scan_measure_observer observer;
};

static void observed_device_create(struct observed_device *observed)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&collection_config.flash_geometry,
                                             &fsim_profile_generic_nor, &observed->device));
    observed->trace = (struct scan_update_trace){NULL, 0U, 0U, false, 0U, false};
    for (size_t sector = 0U; sector < 16U; ++sector) {
        observed->sector_holds_programmed[sector] = false;
    }
}

/* Marks the sectors that the preload has programmed, then attaches the observer to the device. */
static void observed_device_attach(struct observed_device *observed)
{
    observed->observer = (struct scan_measure_observer){
        .trace = &observed->trace,
        .device = observed->device,
        .erased_value = fsim_profile_generic_nor.erased_value,
        .sector_size_bytes = collection_config.flash_geometry.sector_size_bytes,
        .sector_count = collection_config.flash_geometry.sector_count,
        .sector_holds_programmed = observed->sector_holds_programmed,
        .failed = false,
    };
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_mark_preloaded_sectors(&observed->observer));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_set_operation_observer(
                            observed->device, scan_record_measured_operation, &observed->observer));
}

static void observed_device_destroy(struct observed_device *observed)
{
    fsim_device_destroy(observed->device);
    free(observed->trace.operations);
}

/* Programs one byte of `device` at `address_bytes`. */
static void program_byte(struct fsim_device *device, size_t address_bytes, uint8_t value)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, address_bytes, &value, 1U));
}

static void erase_sector(struct fsim_device *device, size_t sector)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, sector));
}

/* Sector 1 is blank at the attach. Operation 1 programs it, and operation 2 erases it, so the erase
 * is a collection. */
static void test_observer_flags_erase_of_a_sector_its_program_wrote(void)
{
    struct observed_device observed;
    observed_device_create(&observed);
    observed_device_attach(&observed);
    program_byte(observed.device, collection_config.flash_geometry.sector_size_bytes, 0x00U);
    erase_sector(observed.device, 1U);
    TEST_ASSERT_EQUAL_UINT64(2U, observed.trace.count);
    expect_program_operation(&observed.trace, 1U, 1U);
    expect_erase_operation(&observed.trace, 2U, 1U, true);
    observed_device_destroy(&observed);
}

/* Sector 3 is programmed before the attach. The first erase reclaims it, and the second erase finds
 * it blank, so only the first erase is a collection. */
static void test_observer_clears_the_sector_flag_at_each_erase(void)
{
    struct observed_device observed;
    observed_device_create(&observed);
    program_byte(observed.device, 3U * collection_config.flash_geometry.sector_size_bytes, 0x00U);
    observed_device_attach(&observed);
    erase_sector(observed.device, 3U);
    erase_sector(observed.device, 3U);
    TEST_ASSERT_EQUAL_UINT64(2U, observed.trace.count);
    expect_erase_operation(&observed.trace, 1U, 3U, true);
    expect_erase_operation(&observed.trace, 2U, 3U, false);
    observed_device_destroy(&observed);
}

/* Sector 2 is blank at the attach and no program reaches it, so its erase is not a collection. */
static void test_observer_does_not_flag_an_erase_of_a_blank_sector(void)
{
    struct observed_device observed;
    observed_device_create(&observed);
    observed_device_attach(&observed);
    erase_sector(observed.device, 2U);
    TEST_ASSERT_EQUAL_UINT64(1U, observed.trace.count);
    expect_erase_operation(&observed.trace, 1U, 2U, false);
    observed_device_destroy(&observed);
}

/* Sector 4 holds a byte the preload programmed before the attach, so its erase is a collection. */
static void test_observer_flags_an_erase_of_a_sector_the_preload_programmed(void)
{
    struct observed_device observed;
    observed_device_create(&observed);
    program_byte(observed.device, 4U * collection_config.flash_geometry.sector_size_bytes, 0x00U);
    observed_device_attach(&observed);
    erase_sector(observed.device, 4U);
    TEST_ASSERT_EQUAL_UINT64(1U, observed.trace.count);
    expect_erase_operation(&observed.trace, 1U, 4U, true);
    observed_device_destroy(&observed);
}

/* Sector 5 holds only bytes in the erased state, which a program may write over, so its erase is
 * not a collection. */
static void test_observer_does_not_flag_a_sector_holding_only_erased_bytes(void)
{
    struct observed_device observed;
    observed_device_create(&observed);
    program_byte(observed.device, 5U * collection_config.flash_geometry.sector_size_bytes, 0xFFU);
    observed_device_attach(&observed);
    erase_sector(observed.device, 5U);
    TEST_ASSERT_EQUAL_UINT64(1U, observed.trace.count);
    expect_erase_operation(&observed.trace, 1U, 5U, false);
    observed_device_destroy(&observed);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_littlefs_preloaded_update_erases_a_sector_holding_preloaded_bytes);
    RUN_TEST(test_esp_idf_nvs_update_erases_the_sector_its_program_wrote);
    RUN_TEST(test_flashdb_update_erases_the_sector_its_programs_wrote);
    RUN_TEST(test_spiffs_preloaded_update_erases_a_sector_holding_preloaded_bytes);
    RUN_TEST(test_flashkv_update_erases_only_a_blank_sector);
    RUN_TEST(test_zms_update_erases_only_blank_sectors);
    RUN_TEST(test_zephyr_nvs_update_erases_only_a_blank_sector);
    RUN_TEST(test_observer_flags_erase_of_a_sector_its_program_wrote);
    RUN_TEST(test_observer_clears_the_sector_flag_at_each_erase);
    RUN_TEST(test_observer_does_not_flag_an_erase_of_a_blank_sector);
    RUN_TEST(test_observer_flags_an_erase_of_a_sector_the_preload_programmed);
    RUN_TEST(test_observer_does_not_flag_a_sector_holding_only_erased_bytes);
    return UNITY_END();
}
