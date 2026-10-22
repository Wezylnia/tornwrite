#include <stdio.h>

#include <flashkv_kv/scan_target.h>
#include <flashsim/flashsim.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_scan_target_is_named_flashkv(void)
{
    TEST_ASSERT_EQUAL_STRING("flashkv", flashkv_scan_target()->name);
}

static void test_scan_target_supports_only_the_comparison_geometry(void)
{
    const struct scan_target *target = flashkv_scan_target();
    const struct fsim_geometry comparison = {.sector_size_bytes = 4096U,
                                             .sector_count = 16U,
                                             .read_unit_bytes = 1U,
                                             .program_unit_bytes = 1U};
    const struct fsim_geometry other_sector_count = {.sector_size_bytes = 4096U,
                                                     .sector_count = 8U,
                                                     .read_unit_bytes = 1U,
                                                     .program_unit_bytes = 1U};
    const struct fsim_geometry wide_units = {.sector_size_bytes = 256U,
                                             .sector_count = 8U,
                                             .read_unit_bytes = 16U,
                                             .program_unit_bytes = 16U};
    TEST_ASSERT_TRUE(target->supports_geometry(&comparison));
    TEST_ASSERT_FALSE(target->supports_geometry(&other_sector_count));
    TEST_ASSERT_FALSE(target->supports_geometry(&wide_units));
}

/* The campaign for seed 0x20261018 runs every case of the one-key update to completion and finds no
 * violation. */
static void test_campaign_completes_without_violations(void)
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
        scan_run_campaign(flashkv_scan_target(), &config, output, &summary);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.skipped_target_count);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scan_target_is_named_flashkv);
    RUN_TEST(test_scan_target_supports_only_the_comparison_geometry);
    RUN_TEST(test_campaign_completes_without_violations);
    return UNITY_END();
}
