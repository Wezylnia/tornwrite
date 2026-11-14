/* Explorations of the interrupted erase of LittleFS in 8x256-prog16 at seed 0x20261018. Its update
 * makes 188 flash operations, 3 of them programs, from operation 33, and one erase, at operation
 * 105. The erase needs no pre-program step. Each case walks the choices of its torn erase: the base
 * of the erased sector, and the outcome of each deferred byte at its first access, which the bound
 * limits. The walks are deterministic, so their counts are exact. None of them violates a rule. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <explore/explore.h>
#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <unity.h>

static const struct scan_config erase_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Explores the erase case at `cut_operation_index` with `limits`, without a watch, and returns its
 * result, which the caller releases. Fails the test when the exploration itself fails. */
static struct explore_case_result explore_erase_or_fail(uint64_t cut_operation_index,
                                                        struct explore_limits limits)
{
    const struct scan_target *target = littlefs_scan_target();
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(target, &erase_config, &plan));
    struct explore_case_result result = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_erase_case_watched(target, &erase_config, &plan,
                                                     cut_operation_index, &limits, NULL, &result));
    return result;
}

/* Checks the run, pruning and state counts of `result`, and that no run violated a rule. */
static void expect_counts(const struct explore_case_result *result, uint64_t run_count,
                          uint64_t pruned_run_count, uint64_t state_count)
{
    TEST_ASSERT_EQUAL_UINT64(run_count, result->run_count);
    TEST_ASSERT_EQUAL_UINT64(pruned_run_count, result->pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(state_count, result->state_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result->violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result->first_violation_run);
    TEST_ASSERT_NULL(result->violation_rule);
}

/* With a bound of 0 the torn erase draws its base once, erased or unchanged, and the bytes of the
 * sector take that base at their first access without a draw. The two bases give the two runs, and
 * they reach two states. */
static void test_erase_case_with_bound_zero_walks_the_two_base_outcomes(void)
{
    const struct explore_limits limits = {2U, 4096U, false, false, 0U, 0U, false};
    struct explore_case_result result = explore_erase_or_fail(105U, limits);
    TEST_ASSERT_TRUE(result.complete);
    expect_counts(&result, 2U, 0U, 2U);
    explore_case_result_destroy(&result);
}

/* With a bound of 1, the first access of a deferred byte draws one of three outcomes, while the
 * device has taken no deviation. The walk covers every sequence of these draws with at most one
 * deviation: 1408 runs reach 212 states. Pruning stops 72 of those runs at a state that an earlier
 * run reached, and skips the runs below each of them, so 1148 runs remain. Both walks reach the
 * same 212 states. */
static void test_erase_case_with_bound_one_reaches_the_same_states_with_and_without_pruning(void)
{
    const struct explore_limits without_pruning = {2U, 4096U, false, false, 0U, 1U, false};
    struct explore_case_result unpruned = explore_erase_or_fail(105U, without_pruning);
    TEST_ASSERT_TRUE(unpruned.complete);
    expect_counts(&unpruned, 1408U, 0U, 212U);
    explore_case_result_destroy(&unpruned);

    const struct explore_limits with_pruning = {2U, 4096U, true, false, 0U, 1U, false};
    struct explore_case_result pruned = explore_erase_or_fail(105U, with_pruning);
    TEST_ASSERT_TRUE(pruned.complete);
    expect_counts(&pruned, 1148U, 72U, 212U);
    explore_case_result_destroy(&pruned);
}

/* With a bound of 2 the walk has more than 100000 runs, so it stops at the run limit of 2048. The
 * first 2048 runs of the depth-first walk are pinned. Without pruning they reach 161 states. With
 * pruning, 232 of them stop early, and the same number of runs reach 208 states. */
static void test_erase_case_with_bound_two_stops_at_the_run_limit_with_its_states(void)
{
    const struct explore_limits without_pruning = {2U, 2048U, false, false, 0U, 2U, false};
    struct explore_case_result unpruned = explore_erase_or_fail(105U, without_pruning);
    TEST_ASSERT_FALSE(unpruned.complete);
    expect_counts(&unpruned, 2048U, 0U, 161U);
    explore_case_result_destroy(&unpruned);

    const struct explore_limits with_pruning = {2U, 2048U, true, false, 0U, 2U, false};
    struct explore_case_result pruned = explore_erase_or_fail(105U, with_pruning);
    TEST_ASSERT_FALSE(pruned.complete);
    expect_counts(&pruned, 2048U, 232U, 208U);
    explore_case_result_destroy(&pruned);
}

/* Operation 33 is a program, so the first run of an erase case refuses it, and the result is
 * cleared. */
static void test_erase_case_refuses_a_program_operation_in_its_first_run(void)
{
    const struct scan_target *target = littlefs_scan_target();
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(target, &erase_config, &plan));
    const struct explore_limits limits = {2U, 4096U, false, false, 0U, 0U, false};
    struct explore_case_result result = {0};
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        explore_erase_case_watched(target, &erase_config, &plan, 33U, &limits, NULL, &result));
    TEST_ASSERT_FALSE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(0U, result.run_count);
}

/* The erase campaign writes one record for the one erase of the update, with the cut kind `erase`
 * before the value-change bound of the line. With a bound of 0 the case makes the two runs of its
 * base outcomes. */
static void test_erase_campaign_writes_one_record_with_the_erase_cut_kind(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {2U, 4096U, false, false, 0U, 0U, false};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    struct explore_summary summary = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_run_erase_campaign(target, &erase_config, &limits,
                                                                     stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(2U, summary.run_count);

    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    char text[4096] = {0};
    const size_t read_count = fread(text, 1U, sizeof(text) - 1U, stream);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)strlen(text), (uint64_t)read_count);
    TEST_ASSERT_NOT_NULL(strstr(text, "\"cut_operation_index\":105,\"cut_kind\":\"erase\","
                                      "\"max_value_changes\":2,"));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_erase_case_with_bound_zero_walks_the_two_base_outcomes);
    RUN_TEST(test_erase_case_with_bound_one_reaches_the_same_states_with_and_without_pruning);
    RUN_TEST(test_erase_case_with_bound_two_stops_at_the_run_limit_with_its_states);
    RUN_TEST(test_erase_case_refuses_a_program_operation_in_its_first_run);
    RUN_TEST(test_erase_campaign_writes_one_record_with_the_erase_cut_kind);
    return UNITY_END();
}
