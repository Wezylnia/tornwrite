#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <easyflash_kv/scan_target.h>
#include <explore/explore.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

/* The explorer's program cut 45349 of the EasyFlash cell after the plain preload of seed 0x20261018
 * on the 16x4096-prog1 flash. The case runs one run with no value change, pruning on, settled
 * unstable bits, one mixed byte and one erase deviation, as the explorer does. After the cut, the
 * library reads a header through a refused port read; the adapter leaves zeros in the buffer of a
 * refused read, so the run ends with one state, no violation and no library assertion, in every
 * build. */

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

static const struct explore_limits limits = {
    .max_value_changes = 0U,
    .max_runs_per_case = 1U,
    .prune_states = true,
    .program_settles_unstable_bits = true,
    .max_mixed_bytes = 1U,
    .max_erase_deviations = 1U,
    .hold_reads_until_released = false,
};

void setUp(void)
{
}

void tearDown(void)
{
}

/* The one run of the case ends with one state, no pruning and no violation, and the run limit is
 * reached, so the case is not complete. */
static void test_program_cut_45349_ends_its_one_run_without_violation(void)
{
    const struct scan_target *target = easyflash_scan_target();
    struct scan_preload_plan plan = {false, 0U};
    struct explore_case_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(target, &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        explore_case_watched(target, &config, &plan, CUT_OPERATION_INDEX, &limits, NULL, &result));
    TEST_ASSERT_EQUAL_UINT64(1U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(1U, result.state_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.violating_run_count);
    TEST_ASSERT_FALSE(result.complete);
    TEST_ASSERT_NULL(result.violation_rule);
    explore_case_result_destroy(&result);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_program_cut_45349_ends_its_one_run_without_violation);
    return UNITY_END();
}
