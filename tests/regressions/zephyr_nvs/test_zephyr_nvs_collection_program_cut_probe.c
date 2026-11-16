#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zephyr_nvs_kv/scan_target.h>

/* A torn program at flash operation 20693 of the Zephyr NVS update after a collection preload of
 * seed 0x20261018 on the 16x4096-prog1 flash, on zephyr-at-004296ca, the parent of the commit that
 * holds the fix of zephyr#26407. The preload has 2549 filler puts. The case has two choices, 2 then
 * 1, and no value change. The recovery's write probe then fails, and the run reports
 * recovery_not_writable.
 *
 * This test does not reproduce zephyr#26407: that defect loses data or loops endlessly after a torn
 * ATE met by garbage collection, and no such outcome is reported here. The violation is an
 * unclassified candidate. Its rule and probe step match those of the write probe over an unsettled
 * byte, but the byte state at the frontier is not measured on this
 * tree. */

#define CUT_OPERATION_INDEX         20693U
#define COLLECTION_PLAN_FILLER_PUTS 2549U
#define PROBE_FAILED_RULE           "recovery_not_writable"
#define PROBE_FAILED_DETAILS        "store could not write, read back and remove the probe key"

static const struct scan_config config = {.flash_geometry = {.sector_size_bytes = 4096U,
                                                             .sector_count = 16U,
                                                             .read_unit_bytes = 1U,
                                                             .program_unit_bytes = 1U},
                                          .workload_seed = UINT64_C(0x20261018),
                                          .preload_before_update = true,
                                          .preload_collection = true};

static const uint32_t choices[] = {2U, 1U};

/* Runs the torn program at the cut with the collection plan of this tree and no value change, on
 * the replayed choices. The plan must reach its filler count. */
static struct scan_deferred_result replay_program_cut(void)
{
    struct scan_preload_plan plan = {false, 0U};
    struct choice_driver *driver = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_collection(zephyr_nvs_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_create_replay(choices, sizeof(choices) / sizeof(choices[0]), &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_deferred_case_planned(
                                              zephyr_nvs_scan_target(), &config, &plan,
                                              CUT_OPERATION_INDEX, 0U, driver, NULL, &result));
    choice_driver_destroy(driver);
    return result;
}

static void test_collection_plan_on_this_tree_reaches_its_filler_count(void)
{
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_collection(zephyr_nvs_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(COLLECTION_PLAN_FILLER_PUTS, plan.filler_put_count);
}

static void test_program_cut_20693_with_no_value_change_fails_the_write_probe(void)
{
    const struct scan_deferred_result result = replay_program_cut();

    TEST_ASSERT_EQUAL_STRING(PROBE_FAILED_RULE, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(PROBE_FAILED_DETAILS, result.details);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

void setUp(void)
{
}

void tearDown(void)
{
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_collection_plan_on_this_tree_reaches_its_filler_count);
    RUN_TEST(test_program_cut_20693_with_no_value_change_fails_the_write_probe);
    return UNITY_END();
}
