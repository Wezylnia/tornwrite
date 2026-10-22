#include <stdio.h>

#include <flashdb_kv/scan_target.h>
#include <flashsim/flashsim.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "stream_checks.h"

/* The recovery loss of the campaign for seed 0x20261018, as the scan writes it. */
static const char recovery_loss_record[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flash"
    "db\",\"workload_seed\":539365400,\"cut_operation_index\":156,\"fault_m"
    "odel\":\"torn_program\",\"choice_sequence\":[0,2,0,1,1,0,0],\"violatio"
    "n_rule\":\"cut_partial_value\",\"details\":\"recovered state is neithe"
    "r complete update state\"}\n";

/* The weak-sector loss of the same campaign, as the scan writes it. */
static const char weak_sector_loss_record[] =
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"flash"
    "db\",\"workload_seed\":539365400,\"cut_operation_index\":338,\"fault_m"
    "odel\":\"weak_sector\",\"choice_sequence\":[1,2,1,1,1,1,0,1,0,1,1,0,2"
    ",1,2,1,1,0,0,0,1,2,0,0,0,2,0,2,0,2,2,1,0,2,2,2,0,1,0,1,2,2,1,1,0"
    ",1,0,0,0,1,0,2,2,1,0,0,2,2,0,0,0,2,0,2,1,1,0,1,1,1,0,1,1,1,2,1,2"
    ",1,1,2,1,1,1,2,0,2,0,1,0,0,2,1,0,0,0,1,0,1,0,1,1,2,0,0,1,1,1,0,2"
    ",2,0,0,0,2,1,1,2,1,2,2,2,0,2,1,0,1,2,0,1,2,1,1,1,1,2,0,1,1,2,0,2"
    ",0,1,0,2,0,1,1,0,2,0,2,0,2,2,2,1,2,0,2,0,2,1,0,1,1,0,2,2,2,1,0,1"
    ",2,1,2,2,1,2,2,1,0,1,0,0,2,2,1,1,0,0,1,0,1,2,2,0,0,2,1,2,2,0,1,2"
    ",0,1,0,2,1,2,2,0,2,0,0,0,0,0,0,2,2,2,0,0,0,1,1,2,0,2,0,0,1,0,0,0"
    ",0,0,1,0,0,0,1,1,1,1,1,1,0,0,0,1,1,0,0,1,0,1,0,0,0,0,1,0,0,1,1,0"
    ",1,1,0,1,0,0,0,1,1,0,1,1,0,0,1,1,0,0,1,0,1,1,1,0,1,1,1,1,1,0,0,0"
    ",1,0,0,1,1,1,0,0,1,1,1,0,0,1,1,1,1,0,0,0,0,1,0,1,1,1,1,1,1,0,0,1"
    ",1,0,0,0,0,0,0,0,0,1,1,1,0,0,1,0,1,0,0,1,0,0,0],\"violation_rule\""
    ":\"confirmed_write_missing\",\"details\":\"committed update differs f"
    "rom the expected state\"}\n";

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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scan_target_is_named_flashdb);
    RUN_TEST(test_scan_target_supports_only_the_flash_layout);
    RUN_TEST(test_campaign_reports_the_recovery_loss_and_the_weak_sector_loss);
    return UNITY_END();
}
