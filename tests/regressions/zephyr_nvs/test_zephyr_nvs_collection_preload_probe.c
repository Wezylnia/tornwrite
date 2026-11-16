#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zephyr_nvs_kv/scan_target.h>

/* One torn program of the Zephyr NVS store of zephyr-at-c200ff1e, replayed after a collection
 * preload of seed 0x20261018 on the 16x4096-prog1 flash. The preload fills the store with 2534
 * puts, the filler count that scan_plan_collection gives for this seed and geometry, so that the
 * update erases a sector that holds programmed bytes. The cut is at flash operation 21440, and the
 * case has two choices: 2, then 1. The run uses the generic NOR profile, which does not settle the
 * unstable bits that a program reaches.
 *
 * With no value change, the recovery's erased check reads the interrupted byte at the data position
 * as 0xff. The write probe then programs its key over that byte, the read-back differs from the
 * value written, and the run reports recovery_not_writable.
 *
 * This tree holds the fix of zephyr#103029 (its code commit is c200ff1e), so the
 * replay is a post-fix control of that issue. Its outcome is recovery_not_writable,
 * not the mount failure that the issue describes. The collection exploration of
 * this tree gives one violating run of 24 at bound 0 and three of 420 at bound 1;
 * the pinned tree gives none in 16 and in 386 runs. */

#define CUT_OPERATION_INDEX         21440U
#define COLLECTION_PLAN_FILLER_PUTS 2534U
#define PROBE_FAILED_RULE           "recovery_not_writable"
#define PROBE_FAILED_DETAILS        "store could not write, read back and remove the probe key"

static const struct scan_config config = {.flash_geometry = {.sector_size_bytes = 4096U,
                                                             .sector_count = 16U,
                                                             .read_unit_bytes = 1U,
                                                             .program_unit_bytes = 1U},
                                          .workload_seed = UINT64_C(0x20261018),
                                          .preload_before_update = true,
                                          .preload_collection = true};

static const struct scan_preload_plan collection_plan = {
    .reached = true, .filler_put_count = COLLECTION_PLAN_FILLER_PUTS};

static const uint32_t choices[] = {2U, 1U};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Runs the deferred case at the cut with no value change on the replayed choices, under the
 * collection plan, and returns its outcome. */
static struct scan_deferred_result replay(void)
{
    struct choice_driver *driver = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_create_replay(choices, sizeof(choices) / sizeof(choices[0]), &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_deferred_case_planned(
                                              zephyr_nvs_scan_target(), &config, &collection_plan,
                                              CUT_OPERATION_INDEX, 0U, driver, NULL, &result));
    choice_driver_destroy(driver);
    return result;
}

static void test_write_probe_fails_after_a_collection_preload_with_no_value_change(void)
{
    const struct scan_deferred_result result = replay();

    TEST_ASSERT_EQUAL_STRING(PROBE_FAILED_RULE, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(PROBE_FAILED_DETAILS, result.details);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_write_probe_fails_after_a_collection_preload_with_no_value_change);
    return UNITY_END();
}
