#include <stdio.h>
#include <stdlib.h>

#include <flashdb_kv/scan_target.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "scan_internal.h"
#include "stream_checks.h"

/* The recovery loss of the campaign for seed 0x20261018, as the scan writes it. */
static const char recovery_loss_record[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashdb\","
    "\"workload_seed\":539365400,\"cut_operation_index\":156,"
    "\"fault_model\":\"torn_program\",\"choice_sequence\":[0,2,0,1,1,0],"
    "\"violation_rule\":\"cut_partial_value\","
    "\"details\":\"recovered state is neither complete update state\"}\n";

/* The weak-sector loss of the same campaign, as the scan writes it. */
static const char weak_sector_loss_record[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashdb\","
    "\"workload_seed\":539365400,\"cut_operation_index\":338,\"fault_model\":\"weak_sector\","
    "\"choice_sequence\":[1,2,1,1,1,1,0,1,0,1,1,0,2,1,2,1,1,0,0,0,1,2,0,0,0,2,0,2,0,2,2,1,0,"
    "2,2,2,0,1,0,1,2,2,1,1,0,1,0,0,0,1,0,2,2,1,0,0,2,2,0,0,0,2,0,2,1,1,0,1,1,1,0,1,1,1,2,1,2,"
    "1,1,2,1,1,1,2,0,2,0,1,0,0,2,1,0,0,0,1,0,1,0,1,1,2,0,0,1,1,1,0,2,2,0,0,0,2,1,1,2,1,2,2,2,"
    "0,2,1,0,1,2,0,1,2,1,1,1,1,2,0,1,1,2,0,2,0,1,0,2,0,1,1,0,2,0,2,0,2,2,2,1,2,0,2,0,2,1,0,1,"
    "1,0,2,2,2,1,0,1,2,1,2,2,1,2,2,1,0,1,0,0,2,2,1,1,0,0,1,0,1,2,2,0,0,2,1,2,2,0,1,2,0,1,0,2,"
    "1,2,2,0,2,0,0,0,0,0,0,2,2,2,0,0,0,1,1,2,0,2,0,0,1,0,0,0,0,0,1,0,0,0,1,1,1,1,1,1,0,0,0,1,"
    "1,0,0,1,0,1,0,0,0,0,1,0,0,1,1,0,1,1,0,1,0,0,0,1,1,0,1,1,0,0,1,1,0,0,1,0,1,1,1,0,1,1,1,1,"
    "1,0,0,0,1,0,0,1,1,1,0,0,1,1,1,0,0,1,1,1,1,0,0,0,0,1,0,1,1,1,1,1,1,0,0,1,1,0,0,0,0,0,0,0,"
    "0,1,1,1,0,0,1,0,1,0,0,1,0,0,0],\"violation_rule\":\"confirmed_write_missing\","
    "\"details\":\"committed update differs from the expected state\"}\n";

/* The torn-program violations of the default campaigns on the two STM32F407 layouts, as the scan
 * writes them. A clean cut can share a cut index with a torn program, so each record is compared
 * whole. */
static const char flashdb_16k_torn_record_0x20261019[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashdb\","
    "\"workload_seed\":539365401,\"cut_operation_index\":47,\"fault_model\":\"torn_program\","
    "\"choice_sequence\":[0,2,0,1,1,0,0,1,1,0],\"violation_rule\":\"cut_partial_value\","
    "\"details\":\"recovered state is neither complete update state\"}\n";
static const char flashdb_16k_torn_record_0x20261020[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashdb\","
    "\"workload_seed\":539365408,\"cut_operation_index\":40,\"fault_model\":\"torn_program\","
    "\"choice_sequence\":[0,2,0,1,1,0],\"violation_rule\":\"cut_partial_value\","
    "\"details\":\"recovered state is neither complete update state\"}\n";
static const char flashdb_128k_torn_record_0x20261019[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashdb\","
    "\"workload_seed\":539365401,\"cut_operation_index\":68,\"fault_model\":\"torn_program\","
    "\"choice_sequence\":[0,2,0,1,1,0,0,1,1,0],\"violation_rule\":\"cut_partial_value\","
    "\"details\":\"recovered state is neither complete update state\"}\n";
static const char flashdb_128k_torn_record_0x20261020[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashdb\","
    "\"workload_seed\":539365408,\"cut_operation_index\":61,\"fault_model\":\"torn_program\","
    "\"choice_sequence\":[0,2,0,1,1,0],\"violation_rule\":\"cut_partial_value\","
    "\"details\":\"recovered state is neither complete update state\"}\n";

/* The weak-sector violations of the default campaigns on the two STM32F407 layouts, as the scan
 * writes them: one per seed and layout, compared whole. */
static const char flashdb_16k_weak_record_0x20261018[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashdb\","
    "\"workload_seed\":539365400,\"cut_operation_index\":629,\"fault_model\":\"weak_sector\","
    "\"choice_sequence\":[1,2,1,1,1,1,0,1,0,1,1,0,2,1,2,1,1,0,0,0,1,2,0,0,0,2,0,2,0,2,2,1,0,"
    "2,2,2,0,1,0,1,2,2,1,1,0,1,0,0,0,1,0,2,2,1,0,0,2,2,0,0,0,2,0,2,1,1,0,1,1,1,0,1,1,1,2,1,2,"
    "1,1,2,1,1,1,2,0,2,0,1,0,0,2,1,0,0,0,1,0,1,0,1,1,2,0,0,1,1,1,0,2,2,0,0,0,2,1,1,2,1,2,2,2,"
    "0,2,1,0,1,2,0,1,2,1,1,1,1,2,0,1,1,2,0,2,0,1,0,2,0,1,1,0,2,0,2,0,2,2,2,1,2,0,2,0,2,1,0,1,"
    "1,0,2,2,2,1,0,1,2,1,2,2,1,2,2,1,0,1,0,0,2,2,1,1,0,0,1,0,1,2,2,0,0,2,1,2,2,0,1,2,0,1,0,2,"
    "1,2,2,0,2,0,0,0,0,0,0,2,2,2,0,0,0,1,1,2,0,2,0,0,1,0,0,0,0,0,1,0,0,0,1,1,1,1,1,1,0,0,0,1,"
    "1,0,0,1,0,1,0,0,0,0,1,0,0,1,1,0,1,1,0,1,0,0,0,1,1,0,1,1,0,0,1,1,0,0,1,0,1,1,1,0,1,1,1,1,"
    "1,0,0,0,1,0,0,1,1,1,0,0,1,1,1,0,0,1,1,1,1,0,0,0,0,1,0,1,1,1,1,1,1,0,0,1,1,0,0,0,0,0,0,0,"
    "0,1,1,1,0,0,1,0,1,0,0,1,0,0,0],\"violation_rule\":\"confirmed_write_missing\","
    "\"details\":\"committed update differs from the expected state\"}\n";

static const char flashdb_16k_weak_record_0x20261019[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashdb\","
    "\"workload_seed\":539365401,\"cut_operation_index\":629,\"fault_model\":\"weak_sector\","
    "\"choice_sequence\":[2,2,0,1,2,2,0,2,0,0,0,0,1,0,2,2,0,2,1,0,0,1,2,2,0,2,0,1,1,1,0,2,0,"
    "0,0,2,1,2,1,2,2,1,1,0,2,2,1,2,2,0,2,0,0,1,2,0,2,0,1,1,1,2,2,1,2,0,1,1,1,0,2,0,0,2,1,2,2,"
    "2,2,0,1,1,1,1,1,1,2,2,1,1,2,0,1,1,1,1,2,1,2,0,2,0,0,1,0,0,0,2,1,2,1,1,1,0,2,1,2,0,2,2,0,"
    "0,0,0,2,0,2,1,0,0,1,1,0,2,0,1,2,1,1,1,0,2,0,2,1,2,1,0,2,0,1,2,1,2,2,2,0,1,1,0,1,2,2,0,2,"
    "2,0,2,2,2,1,0,0,2,2,1,1,0,0,2,1,1,1,0,2,0,1,2,1,2,1,2,0,0,1,1,1,1,2,0,1,1,0,2,2,0,0,1,0,"
    "1,1,2,1,0,0,1,1,2,1,1,1,1,2,2,2,1,1,2,0,1,1,1,1,1,1,1,0,1,1,0,0,1,0,1,1,1,0,1,0,0,1,0,0,"
    "1,0,0,0,0,1,0,0,1,0,1,0,0,1,1,1,1,0,1,0,0,0,0,1,1,1,1,1,1,0,0,1,0,0,0,0,0,1,1,1,0,1,0,0,"
    "1,1,0,1,0,1,1,1,0,0,1,0,1,0,0,1,0,1,1,0,0,0,0,1,0,0,1,0,0,0,0,1,1,0,0,0,0,0,1,1,0,1,1,1,"
    "1,1,0,0,0,0,1,1,1],\"violation_rule\":\"confirmed_write_missing\","
    "\"details\":\"committed update differs from the expected state\"}\n";

static const char flashdb_16k_weak_record_0x20261020[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashdb\","
    "\"workload_seed\":539365408,\"cut_operation_index\":629,\"fault_model\":\"weak_sector\","
    "\"choice_sequence\":[2,0,1,0,2,1,0,1,1,1,0,0,0,0,1,1,2,2,2,2,2,0,2,0,0,1,1,1,1,2,1,0,2,"
    "2,2,1,2,0,2,0,0,1,2,1,1,2,2,2,2,1,0,0,0,1,0,0,1,0,1,2,2,2,1,0,0,2,1,2,2,0,0,1,0,2,2,0,0,"
    "0,0,1,0,0,2,0,1,2,2,0,2,2,1,1,1,0,0,1,0,0,0,2,1,1,1,1,1,2,0,1,2,0,0,1,0,2,2,0,1,1,1,1,0,"
    "1,0,1,1,0,0,0,1,2,2,0,0,0,2,1,1,1,1,2,0,2,0,2,2,1,0,1,1,2,2,0,2,0,1,2,2,0,0,1,2,1,2,0,0,"
    "2,1,0,0,2,1,2,1,1,2,2,1,2,2,2,2,1,0,1,0,1,1,0,2,0,0,2,0,0,0,1,1,1,2,1,2,0,0,1,1,2,1,2,2,"
    "2,0,0,2,1,1,1,0,2,1,1,0,1,2,0,1,1,1,1,2,2,2,1,1,0,1,1,1,1,1,0,0,1,0,1,0,1,0,0,1,1,0,0,0,"
    "1,0,0,1,0,0,1,1,1,0,1,0,0,1,0,1,0,0,1,0,1,0,1,1,0,1,0,1,0,0,1,1,0,1,1,1,1,0,1,1,1,1,1,1,"
    "1,0,0,0,1,1,0,1,0,0,1,0,1,1,1,0,0,1,0,0,0,1,0,1,1,0,0,1,1,1,1,1,1,0,1,1,1,1,0,0,1,0,1,0,"
    "1,0,0,1,0,1,0,1,0],\"violation_rule\":\"confirmed_write_missing\","
    "\"details\":\"committed update differs from the expected state\"}\n";

static const char flashdb_128k_weak_record_0x20261018[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashdb\","
    "\"workload_seed\":539365400,\"cut_operation_index\":4752,"
    "\"fault_model\":\"weak_sector\","
    "\"choice_sequence\":[1,2,1,1,1,1,0,1,0,1,1,0,2,1,2,1,1,0,0,0,1,2,0,0,0,2,0,2,0,2,2,1,0,"
    "2,2,2,0,1,0,1,2,2,1,1,0,1,0,0,0,1,0,2,2,1,0,0,2,2,0,0,0,2,0,2,1,1,0,1,1,1,0,1,1,1,2,1,2,"
    "1,1,2,1,1,1,2,0,2,0,1,0,0,2,1,0,0,0,1,0,1,0,1,1,2,0,0,1,1,1,0,2,2,0,0,0,2,1,1,2,1,2,2,2,"
    "0,2,1,0,1,2,0,1,2,1,1,1,1,2,0,1,1,2,0,2,0,1,0,2,0,1,1,0,2,0,2,0,2,2,2,1,2,0,2,0,2,1,0,1,"
    "1,0,2,2,2,1,0,1,2,1,2,2,1,2,2,1,0,1,0,0,2,2,1,1,0,0,1,0,1,2,2,0,0,2,1,2,2,0,1,2,0,1,0,2,"
    "1,2,2,0,2,0,0,0,0,0,0,2,2,2,0,0,0,1,1,2,0,2,0,0,1,0,0,0,0,0,1,0,0,0,1,1,1,1,1,1,0,0,0,1,"
    "1,0,0,1,0,1,0,0,0,0,1,0,0,1,1,0,1,1,0,1,0,0,0,1,1,0,1,1,0,0,1,1,0,0,1,0,1,1,1,0,1,1,1,1,"
    "1,0,0,0,1,0,0,1,1,1,0,0,1,1,1,0,0,1,1,1,1,0,0,0,0,1,0,1,1,1,1,1,1,0,0,1,1,0,0,0,0,0,0,0,"
    "0,1,1,1,0,0,1,0,1,0,0,1,0,0,0],\"violation_rule\":\"confirmed_write_missing\","
    "\"details\":\"committed update differs from the expected state\"}\n";

static const char flashdb_128k_weak_record_0x20261019[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashdb\","
    "\"workload_seed\":539365401,\"cut_operation_index\":4752,"
    "\"fault_model\":\"weak_sector\","
    "\"choice_sequence\":[2,2,0,1,2,2,0,2,0,0,0,0,1,0,2,2,0,2,1,0,0,1,2,2,0,2,0,1,1,1,0,2,0,"
    "0,0,2,1,2,1,2,2,1,1,0,2,2,1,2,2,0,2,0,0,1,2,0,2,0,1,1,1,2,2,1,2,0,1,1,1,0,2,0,0,2,1,2,2,"
    "2,2,0,1,1,1,1,1,1,2,2,1,1,2,0,1,1,1,1,2,1,2,0,2,0,0,1,0,0,0,2,1,2,1,1,1,0,2,1,2,0,2,2,0,"
    "0,0,0,2,0,2,1,0,0,1,1,0,2,0,1,2,1,1,1,0,2,0,2,1,2,1,0,2,0,1,2,1,2,2,2,0,1,1,0,1,2,2,0,2,"
    "2,0,2,2,2,1,0,0,2,2,1,1,0,0,2,1,1,1,0,2,0,1,2,1,2,1,2,0,0,1,1,1,1,2,0,1,1,0,2,2,0,0,1,0,"
    "1,1,2,1,0,0,1,1,2,1,1,1,1,2,2,2,1,1,2,0,1,1,1,1,1,1,1,0,1,1,0,0,1,0,1,1,1,0,1,0,0,1,0,0,"
    "1,0,0,0,0,1,0,0,1,0,1,0,0,1,1,1,1,0,1,0,0,0,0,1,1,1,1,1,1,0,0,1,0,0,0,0,0,1,1,1,0,1,0,0,"
    "1,1,0,1,0,1,1,1,0,0,1,0,1,0,0,1,0,1,1,0,0,0,0,1,0,0,1,0,0,0,0,1,1,0,0,0,0,0,1,1,0,1,1,1,"
    "1,1,0,0,0,0,1,1,1],\"violation_rule\":\"confirmed_write_missing\","
    "\"details\":\"committed update differs from the expected state\"}\n";

static const char flashdb_128k_weak_record_0x20261020[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flashdb\","
    "\"workload_seed\":539365408,\"cut_operation_index\":4752,"
    "\"fault_model\":\"weak_sector\","
    "\"choice_sequence\":[2,0,1,0,2,1,0,1,1,1,0,0,0,0,1,1,2,2,2,2,2,0,2,0,0,1,1,1,1,2,1,0,2,"
    "2,2,1,2,0,2,0,0,1,2,1,1,2,2,2,2,1,0,0,0,1,0,0,1,0,1,2,2,2,1,0,0,2,1,2,2,0,0,1,0,2,2,0,0,"
    "0,0,1,0,0,2,0,1,2,2,0,2,2,1,1,1,0,0,1,0,0,0,2,1,1,1,1,1,2,0,1,2,0,0,1,0,2,2,0,1,1,1,1,0,"
    "1,0,1,1,0,0,0,1,2,2,0,0,0,2,1,1,1,1,2,0,2,0,2,2,1,0,1,1,2,2,0,2,0,1,2,2,0,0,1,2,1,2,0,0,"
    "2,1,0,0,2,1,2,1,1,2,2,1,2,2,2,2,1,0,1,0,1,1,0,2,0,0,2,0,0,0,1,1,1,2,1,2,0,0,1,1,2,1,2,2,"
    "2,0,0,2,1,1,1,0,2,1,1,0,1,2,0,1,1,1,1,2,2,2,1,1,0,1,1,1,1,1,0,0,1,0,1,0,1,0,0,1,1,0,0,0,"
    "1,0,0,1,0,0,1,1,1,0,1,0,0,1,0,1,0,0,1,0,1,0,1,1,0,1,0,1,0,0,1,1,0,1,1,1,1,0,1,1,1,1,1,1,"
    "1,0,0,0,1,1,0,1,0,0,1,0,1,1,1,0,0,1,0,0,0,1,0,1,1,0,0,1,1,1,1,1,1,0,1,1,1,1,0,0,1,0,1,0,"
    "1,0,0,1,0,1,0,1,0],\"violation_rule\":\"confirmed_write_missing\","
    "\"details\":\"committed update differs from the expected state\"}\n";

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_scan_target_is_named_flashdb(void)
{
    TEST_ASSERT_EQUAL_STRING("flashdb", flashdb_scan_target()->name);
}

/* The flash layouts of the STM32F407 boards that the target takes, besides the layout of 16 sectors
 * of 4096 bytes: four sectors of 16 Kbytes, and seven sectors of 128 Kbytes. Both are read and
 * programmed one byte at a time. */
static const struct fsim_geometry flashdb_stm32_16k_layout = {.sector_size_bytes = 16384U,
                                                              .sector_count = 4U,
                                                              .read_unit_bytes = 1U,
                                                              .program_unit_bytes = 1U};
static const struct fsim_geometry flashdb_stm32_128k_layout = {.sector_size_bytes = 131072U,
                                                               .sector_count = 7U,
                                                               .read_unit_bytes = 1U,
                                                               .program_unit_bytes = 1U};

/* The FlashDB target binds one live instance, and suspends and resumes that binding. A second
 * instance on another device is created while the first is suspended; the first resumes after it
 * is destroyed, and its resume reports BUSY, as DEVICE_ERROR, while the second holds the binding.
 */
static void test_scan_target_suspends_and_resumes_its_binding(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = 16U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    const struct scan_target *target = flashdb_scan_target();
    struct fsim_device *first_device = NULL;
    struct fsim_device *second_device = NULL;
    void *first = NULL;
    void *second = NULL;

    TEST_ASSERT_TRUE(target->static_binding);
    TEST_ASSERT_NOT_NULL(target->suspend);
    TEST_ASSERT_NOT_NULL(target->resume);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &first_device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &second_device));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->create(first_device, &first));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->suspend(first));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, target->suspend(first));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->create(second_device, &second));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_DEVICE_ERROR, target->resume(first));
    target->destroy(second);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->resume(first));
    target->destroy(first);
    fsim_device_destroy(second_device);
    fsim_device_destroy(first_device);
}

static void test_scan_target_supports_only_the_flash_layout(void)
{
    const struct scan_target *target = flashdb_scan_target();
    const struct fsim_geometry supported_layout = {.sector_size_bytes = 4096U,
                                                   .sector_count = 16U,
                                                   .read_unit_bytes = 1U,
                                                   .program_unit_bytes = 1U};
    const struct fsim_geometry other_sector_count = {.sector_size_bytes = 4096U,
                                                     .sector_count = 8U,
                                                     .read_unit_bytes = 1U,
                                                     .program_unit_bytes = 1U};
    const struct fsim_geometry word_program = {.sector_size_bytes = 4096U,
                                               .sector_count = 16U,
                                               .read_unit_bytes = 1U,
                                               .program_unit_bytes = 16U};
    TEST_ASSERT_TRUE(target->supports_geometry(&supported_layout));
    TEST_ASSERT_FALSE(target->supports_geometry(&other_sector_count));
    TEST_ASSERT_FALSE(target->supports_geometry(&word_program));
}

/* The target takes the two STM32F407 layouts. */
static void test_scan_target_takes_the_stm32f407_layouts(void)
{
    const struct scan_target *target = flashdb_scan_target();
    TEST_ASSERT_TRUE(target->supports_geometry(&flashdb_stm32_16k_layout));
    TEST_ASSERT_TRUE(target->supports_geometry(&flashdb_stm32_128k_layout));
}

/* The target refuses a layout that differs from either STM32F407 layout in one parameter: a sector
 * count, a sector size or the program unit. */
static void test_scan_target_refuses_layouts_next_to_the_stm32f407_layouts(void)
{
    const struct scan_target *target = flashdb_scan_target();
    const struct fsim_geometry more_16k_sectors = {.sector_size_bytes = 16384U,
                                                   .sector_count = 5U,
                                                   .read_unit_bytes = 1U,
                                                   .program_unit_bytes = 1U};
    const struct fsim_geometry smaller_16k_sectors = {.sector_size_bytes = 8192U,
                                                      .sector_count = 4U,
                                                      .read_unit_bytes = 1U,
                                                      .program_unit_bytes = 1U};
    const struct fsim_geometry more_128k_sectors = {.sector_size_bytes = 131072U,
                                                    .sector_count = 8U,
                                                    .read_unit_bytes = 1U,
                                                    .program_unit_bytes = 1U};
    const struct fsim_geometry word_program_16k = {.sector_size_bytes = 16384U,
                                                   .sector_count = 4U,
                                                   .read_unit_bytes = 1U,
                                                   .program_unit_bytes = 4U};
    TEST_ASSERT_FALSE(target->supports_geometry(&more_16k_sectors));
    TEST_ASSERT_FALSE(target->supports_geometry(&smaller_16k_sectors));
    TEST_ASSERT_FALSE(target->supports_geometry(&more_128k_sectors));
    TEST_ASSERT_FALSE(target->supports_geometry(&word_program_16k));
}

/* The campaign for seed 0x20261018 has exactly two violations: the recovery loss recorded in
 * tests/regressions/flashdb, and the weak-sector case, whose committed-state check fails after
 * FlashDB accepted the update. Any other violation, including a harness-level one, fails the
 * test. */
static void test_campaign_reports_the_recovery_loss_and_the_weak_sector_loss(void)
{
    const struct scan_config config = {
        .flash_geometry = {.sector_size_bytes = 4096U,
                           .sector_count = 16U,
                           .read_unit_bytes = 1U,
                           .program_unit_bytes = 1U},
        .workload_seed = UINT64_C(0x20261018),
    };
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    const enum scan_status status =
        scan_run_campaign(flashdb_scan_target(), &config, output, &summary);
    TEST_ASSERT_EQUAL_UINT64(54U, stream_count_lines(output));
    TEST_ASSERT_EQUAL_UINT64(1U, stream_count_lines_equal(output, recovery_loss_record));
    TEST_ASSERT_EQUAL_UINT64(1U, stream_count_lines_equal(output, weak_sector_loss_record));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(54U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(2U, summary.violation_count);
}

/* Runs the default campaign of `layout` for `seed`, writes the summary of the run to `summary`, and
 * returns the records as a stream. The caller closes the stream. */
static FILE *run_default_campaign(const struct fsim_geometry *layout, uint64_t seed,
                                  struct scan_summary *summary)
{
    const struct scan_config config = {.flash_geometry = *layout, .workload_seed = seed};
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_campaign(flashdb_scan_target(), &config, output, summary));
    return output;
}

/* Checks the counts that both STM32F407 layouts give: an update of 14 operations, and 38 records,
 * of which 28 are clean cuts, 8 are torn programs, one is a weak-sector case and one is a nested
 * recovery. */
static void expect_stm32f407_campaign_counts(FILE *output, const struct scan_summary *summary)
{
    TEST_ASSERT_EQUAL_UINT64(14U, summary->flash_operations_per_update);
    TEST_ASSERT_EQUAL_UINT64(38U, summary->record_count);
    TEST_ASSERT_EQUAL_UINT64(28U, summary->clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(8U, summary->torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary->weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary->nested_recovery_cases);
    TEST_ASSERT_EQUAL_UINT64(38U, stream_count_lines(output));
}

/* The 16 Kbyte layout, seed 0x20261018: the weak-sector case at cut 629 is the only violation. */
static void test_campaign_on_the_16k_stm32f407_layout_for_seed_0x20261018_has_one_violation(void)
{
    struct scan_summary summary = {0};
    FILE *output = run_default_campaign(&flashdb_stm32_16k_layout, UINT64_C(0x20261018), &summary);
    expect_stm32f407_campaign_counts(output, &summary);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(1U,
                             stream_count_lines_equal(output, flashdb_16k_weak_record_0x20261018));
    TEST_ASSERT_EQUAL_UINT64(
        0U, stream_count_lines_with_field(output, "violation_rule", "\"cut_partial_value\""));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
}

/* The 16 Kbyte layout, seed 0x20261019: a torn program at cut 47 and the weak-sector case at cut
 * 629. The choice sequence 0,2,0,0,0,0,0,1,0,0, which the shrinker leaves, reproduces it. */
static void test_campaign_on_the_16k_stm32f407_layout_for_seed_0x20261019_has_two_violations(void)
{
    struct scan_summary summary = {0};
    FILE *output = run_default_campaign(&flashdb_stm32_16k_layout, UINT64_C(0x20261019), &summary);
    expect_stm32f407_campaign_counts(output, &summary);
    TEST_ASSERT_EQUAL_UINT64(2U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(1U,
                             stream_count_lines_equal(output, flashdb_16k_torn_record_0x20261019));
    TEST_ASSERT_EQUAL_UINT64(1U,
                             stream_count_lines_equal(output, flashdb_16k_weak_record_0x20261019));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
}

/* The 16 Kbyte layout, seed 0x20261020: a torn program at cut 40 and the weak-sector case at cut
 * 629. The choice sequence 0,2,0,0,1,0, which the shrinker leaves, reproduces it. */
static void test_campaign_on_the_16k_stm32f407_layout_for_seed_0x20261020_has_two_violations(void)
{
    struct scan_summary summary = {0};
    FILE *output = run_default_campaign(&flashdb_stm32_16k_layout, UINT64_C(0x20261020), &summary);
    expect_stm32f407_campaign_counts(output, &summary);
    TEST_ASSERT_EQUAL_UINT64(2U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(1U,
                             stream_count_lines_equal(output, flashdb_16k_torn_record_0x20261020));
    TEST_ASSERT_EQUAL_UINT64(1U,
                             stream_count_lines_equal(output, flashdb_16k_weak_record_0x20261020));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
}

/* The 128 Kbyte layout, seed 0x20261018: the weak-sector case at cut 4752 is the only violation. */
static void test_campaign_on_the_128k_stm32f407_layout_for_seed_0x20261018_has_one_violation(void)
{
    struct scan_summary summary = {0};
    FILE *output = run_default_campaign(&flashdb_stm32_128k_layout, UINT64_C(0x20261018), &summary);
    expect_stm32f407_campaign_counts(output, &summary);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(1U,
                             stream_count_lines_equal(output, flashdb_128k_weak_record_0x20261018));
    TEST_ASSERT_EQUAL_UINT64(
        0U, stream_count_lines_with_field(output, "violation_rule", "\"cut_partial_value\""));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
}

/* The 128 Kbyte layout, seed 0x20261019: a torn program at cut 68 and the weak-sector case at cut
 * 4752. The choice sequence 0,2,0,0,0,0,0,1,0,0, which the shrinker leaves, reproduces it.
 */
static void test_campaign_on_the_128k_stm32f407_layout_for_seed_0x20261019_has_two_violations(void)
{
    struct scan_summary summary = {0};
    FILE *output = run_default_campaign(&flashdb_stm32_128k_layout, UINT64_C(0x20261019), &summary);
    expect_stm32f407_campaign_counts(output, &summary);
    TEST_ASSERT_EQUAL_UINT64(2U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(1U,
                             stream_count_lines_equal(output, flashdb_128k_torn_record_0x20261019));
    TEST_ASSERT_EQUAL_UINT64(1U,
                             stream_count_lines_equal(output, flashdb_128k_weak_record_0x20261019));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
}

/* The 128 Kbyte layout, seed 0x20261020: a torn program at cut 61 and the weak-sector case at cut
 * 4752. The choice sequence 0,2,0,0,1,0, which the shrinker leaves, reproduces it. */
static void test_campaign_on_the_128k_stm32f407_layout_for_seed_0x20261020_has_two_violations(void)
{
    struct scan_summary summary = {0};
    FILE *output = run_default_campaign(&flashdb_stm32_128k_layout, UINT64_C(0x20261020), &summary);
    expect_stm32f407_campaign_counts(output, &summary);
    TEST_ASSERT_EQUAL_UINT64(2U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(1U,
                             stream_count_lines_equal(output, flashdb_128k_torn_record_0x20261020));
    TEST_ASSERT_EQUAL_UINT64(1U,
                             stream_count_lines_equal(output, flashdb_128k_weak_record_0x20261020));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
}

/* The flash layout of the campaign for seed 0x20261018: 16 sectors of 4096 bytes, with one byte
 * per read and per program. */
static const struct fsim_geometry flashdb_layout = {.sector_size_bytes = 4096U,
                                                    .sector_count = 16U,
                                                    .read_unit_bytes = 1U,
                                                    .program_unit_bytes = 1U};

/* Measures the update of the preloaded campaign after `filler_put_count` filler puts. The caller
 * frees the operations of the trace. */
static struct scan_update_trace measure_update_after(uint32_t filler_put_count)
{
    const struct scan_campaign campaign = {.target = flashdb_scan_target(),
                                           .geometry = flashdb_layout,
                                           .filler_put_count = filler_put_count,
                                           .preload_before_update = true};
    struct scan_update_trace trace = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_measure_update(&campaign, UINT64_C(0x20261018), &trace));
    return trace;
}

/* Counts the operations of `kind` in `trace`. */
static size_t count_trace_operations(const struct scan_update_trace *trace,
                                     enum fsim_trace_operation kind)
{
    size_t count = 0U;
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].kind == kind) {
            ++count;
        }
    }
    return count;
}

/* Returns the index of the first operation of `kind` in `trace`, or the operation count when the
 * trace holds none. */
static size_t first_trace_operation(const struct scan_update_trace *trace,
                                    enum fsim_trace_operation kind)
{
    for (size_t index = 0U; index < trace->count; ++index) {
        if (trace->operations[index].kind == kind) {
            return index;
        }
    }
    return trace->count;
}

/* The update of the preloaded campaign erases no sector after 1243 filler puts. */
static void test_flashdb_preload_update_erases_no_sector_after_1243_filler_puts(void)
{
    struct scan_update_trace trace = measure_update_after(1243U);
    const size_t erases = count_trace_operations(&trace, FSIM_TRACE_OPERATION_ERASE);
    free(trace.operations);
    TEST_ASSERT_EQUAL_UINT(0U, erases);
}

/* After 1244 filler puts the update erases sector 0 once, at operation 5110 of its trace (counted
 * from 0). The index 5110 is read from that trace, not derived by hand. FlashDB's garbage
 * collection moves the live records out of a sector and formats it (fdb_kvdb.c:1136 calls
 * format_sector, which erases at fdb_kvdb.c:776). It runs when at most
 * FDB_GC_EMPTY_SEC_THRESHOLD empty sectors remain (fdb_kvdb.c:48, 1165). */
static void test_flashdb_preload_update_erases_sector_0_once_after_1244_filler_puts(void)
{
    struct scan_update_trace trace = measure_update_after(1244U);
    const size_t erases = count_trace_operations(&trace, FSIM_TRACE_OPERATION_ERASE);
    const size_t erase_index = first_trace_operation(&trace, FSIM_TRACE_OPERATION_ERASE);
    TEST_ASSERT_EQUAL_UINT(1U, erases);
    TEST_ASSERT_EQUAL_UINT(5110U, erase_index);
    TEST_ASSERT_EQUAL_UINT64(0U, trace.operations[erase_index].address_bytes);
    TEST_ASSERT_EQUAL_UINT64(4096U, trace.operations[erase_index].length_bytes);
    free(trace.operations);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scan_target_is_named_flashdb);
    RUN_TEST(test_scan_target_suspends_and_resumes_its_binding);
    RUN_TEST(test_scan_target_supports_only_the_flash_layout);
    RUN_TEST(test_scan_target_takes_the_stm32f407_layouts);
    RUN_TEST(test_scan_target_refuses_layouts_next_to_the_stm32f407_layouts);
    RUN_TEST(test_campaign_reports_the_recovery_loss_and_the_weak_sector_loss);
    RUN_TEST(test_campaign_on_the_16k_stm32f407_layout_for_seed_0x20261018_has_one_violation);
    RUN_TEST(test_campaign_on_the_16k_stm32f407_layout_for_seed_0x20261019_has_two_violations);
    RUN_TEST(test_campaign_on_the_16k_stm32f407_layout_for_seed_0x20261020_has_two_violations);
    RUN_TEST(test_campaign_on_the_128k_stm32f407_layout_for_seed_0x20261018_has_one_violation);
    RUN_TEST(test_campaign_on_the_128k_stm32f407_layout_for_seed_0x20261019_has_two_violations);
    RUN_TEST(test_campaign_on_the_128k_stm32f407_layout_for_seed_0x20261020_has_two_violations);
    RUN_TEST(test_flashdb_preload_update_erases_no_sector_after_1243_filler_puts);
    RUN_TEST(test_flashdb_preload_update_erases_sector_0_once_after_1244_filler_puts);
    return UNITY_END();
}
