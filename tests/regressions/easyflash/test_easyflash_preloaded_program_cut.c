#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <easyflash_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

/* A torn program at flash operation 45349 of the EasyFlash update after the plain preload of seed
 * 0x20261018 on the 16x4096-prog1 flash, with one mixed byte and no value change. Its choices come
 * from a random driver seeded with the workload seed. The library's assertion in the store call
 * returns to the adapter's return point, so the case completes and reports no violation: its
 * recovered state matches a complete update state. */

#define CUT_OPERATION_INDEX 45349U

static const struct scan_config config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .preload_before_update = true,
    .program_settles_unstable_bits = true,
    .max_mixed_bytes = 1U,
    .max_erase_deviations = 1U,
};

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_program_cut_45349_returns_a_status_instead_of_spinning(void)
{
    const struct scan_target *target = easyflash_scan_target();
    struct scan_preload_plan plan = {false, 0U};
    struct choice_driver *driver = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(target, &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(config.workload_seed, &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_deferred_case_planned(target, &config, &plan,
                                                                         CUT_OPERATION_INDEX, 0U,
                                                                         driver, NULL, &result));
    choice_driver_destroy(driver);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", result.details);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_program_cut_45349_returns_a_status_instead_of_spinning);
    return UNITY_END();
}
