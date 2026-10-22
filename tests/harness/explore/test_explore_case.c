/* Statuses that no test returns: NO_MEMORY, from the host allocations of the walk, and
 * DEVICE_ERROR, which the walk returns when a choice driver or a scan run reports a failure. The
 * simulator does not model a flash failure, so no input reaches the failure paths of the layers
 * below the walk. */

#include <stdint.h>
#include <stdlib.h>

#include <choice/choice.h>
#include <explore/explore.h>
#include <flashdb_kv/scan_target.h>
#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zephyr_nvs_kv/scan_target.h>

static const struct scan_config littlefs_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

static const struct scan_config flashdb_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

static const struct scan_config zephyr_nvs_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Returns the first program operation of the update of `config`. */
static uint64_t first_program_index(const struct scan_target *target,
                                    const struct scan_config *config)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_list_program_targets(target, config, &indices, &count));
    /* The update of this layout and seed has three program operations. */
    TEST_ASSERT_EQUAL_UINT(3U, count);
    const uint64_t first = indices[0];
    free(indices);
    return first;
}

/* Returns the last program operation of the update of `config`. */
static uint64_t last_program_index(const struct scan_target *target,
                                   const struct scan_config *config)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_list_program_targets(target, config, &indices, &count));
    /* The update of this layout and seed has three program operations. */
    TEST_ASSERT_EQUAL_UINT(3U, count);
    uint64_t last = 0U;
    for (size_t index = 0U; index < count; ++index) {
        if (indices[index] > last) {
            last = indices[index];
        }
    }
    free(indices);
    return last;
}

/* Explores one case and fails the test when the exploration itself fails. The caller releases the
 * result. */
static struct explore_case_result explore_or_fail(const struct scan_target *target,
                                                  const struct scan_config *config,
                                                  uint64_t cut_operation_index,
                                                  struct explore_limits limits)
{
    struct explore_case_result result = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_case(target, config, cut_operation_index, &limits, &result));
    return result;
}

static void test_limits_need_at_least_one_run_and_arguments_are_checked(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t cut = first_program_index(target, &littlefs_config);
    const struct explore_limits no_runs = {0U, 0U, true};
    const struct explore_limits one_run = {0U, 1U, true};
    struct explore_case_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_case(target, &littlefs_config, cut, &no_runs, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_case(NULL, &littlefs_config, cut, &one_run, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_case(target, NULL, cut, &one_run, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_case(target, &littlefs_config, cut, NULL, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_case(target, &littlefs_config, cut, &one_run, NULL));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_case(target, &littlefs_config, 1U, &one_run, &result));
}

static void test_a_fully_explored_case_counts_its_runs_and_states(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t cut = first_program_index(target, &littlefs_config);
    const struct explore_limits limits = {0U, 4096U, true};
    struct explore_case_result result = explore_or_fail(target, &littlefs_config, cut, limits);

    TEST_ASSERT_TRUE(result.complete);
    /* The walk of the first LittleFS cut has four runs, four states, and no pruned run. */
    TEST_ASSERT_EQUAL_UINT64(4U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(4U, result.state_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.pruned_run_count);
    explore_case_result_destroy(&result);
}

/* The choices of the unpruned walk's first violation at FlashDB cut 163, seed 0x20261018, with two
 * value changes. That violation is mount_divergence, at run 32. It needs a draw after the
 * checkpoint, so a walk that skips the continuations of a state does not reach it. */
static const uint32_t flashdb_cut_163_first_violation_choices[] = {2U, 0U, 0U, 0U, 0U, 0U, 0U,
                                                                   0U, 0U, 0U, 0U, 1U, 0U};

/* Checks that `actual` has the first violation of `expected`: the same rule, details and choices.
 * A case without a violation in `expected` has none in `actual`. */
static void assert_same_first_violation(const struct explore_case_result *expected,
                                        const struct explore_case_result *actual)
{
    if (expected->violation_rule == NULL) {
        TEST_ASSERT_NULL(actual->violation_rule);
        TEST_ASSERT_EQUAL_UINT(0U, actual->violation_choice_count);
        return;
    }
    TEST_ASSERT_EQUAL_STRING(expected->violation_rule, actual->violation_rule);
    TEST_ASSERT_EQUAL_STRING(expected->details, actual->details);
    TEST_ASSERT_EQUAL_UINT(expected->violation_choice_count, actual->violation_choice_count);
    for (size_t index = 0U; index < expected->violation_choice_count; ++index) {
        TEST_ASSERT_EQUAL_UINT32(expected->violation_choices[index],
                                 actual->violation_choices[index]);
    }
}

/* Explores one case with pruning on and off, and checks that both walks have the same first
 * violation. */
static void assert_pruning_keeps_the_first_violation(const struct scan_target *target,
                                                     const struct scan_config *config,
                                                     uint64_t cut_operation_index)
{
    const struct explore_limits pruned = {2U, 4096U, true};
    const struct explore_limits unpruned = {2U, 4096U, false};
    struct explore_case_result with_pruning =
        explore_or_fail(target, config, cut_operation_index, pruned);
    struct explore_case_result without_pruning =
        explore_or_fail(target, config, cut_operation_index, unpruned);

    assert_same_first_violation(&without_pruning, &with_pruning);
    explore_case_result_destroy(&with_pruning);
    explore_case_result_destroy(&without_pruning);
}

/* Checks the first violation of every program target of the update at `config`, with pruning on
 * and off. */
static void assert_pruning_keeps_the_first_violation_of_each_case(const struct scan_target *target,
                                                                  const struct scan_config *config,
                                                                  size_t expected_count)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_list_program_targets(target, config, &indices, &count));
    TEST_ASSERT_EQUAL_UINT(expected_count, count);
    for (size_t index = 0U; index < count; ++index) {
        assert_pruning_keeps_the_first_violation(target, config, indices[index]);
    }
    free(indices);
}

/* The unpruned walk of FlashDB cut 163 finds mount_divergence with the choices above, and the
 * pruned walk finds the same violation. */
static void test_pruning_keeps_the_first_violation_of_flashdb_cut_163(void)
{
    const struct explore_limits pruned = {2U, 4096U, true};
    const struct explore_limits unpruned = {2U, 4096U, false};
    struct explore_case_result with_pruning =
        explore_or_fail(flashdb_scan_target(), &flashdb_config, 163U, pruned);
    struct explore_case_result without_pruning =
        explore_or_fail(flashdb_scan_target(), &flashdb_config, 163U, unpruned);

    TEST_ASSERT_EQUAL_STRING("mount_divergence", without_pruning.violation_rule);
    TEST_ASSERT_EQUAL_STRING("second cold mount differs from the first", without_pruning.details);
    TEST_ASSERT_EQUAL_UINT(13U, without_pruning.violation_choice_count);
    for (size_t index = 0U; index < 13U; ++index) {
        TEST_ASSERT_EQUAL_UINT32(flashdb_cut_163_first_violation_choices[index],
                                 without_pruning.violation_choices[index]);
    }
    assert_same_first_violation(&without_pruning, &with_pruning);
    explore_case_result_destroy(&with_pruning);
    explore_case_result_destroy(&without_pruning);
}

/* Pruning keeps the first violation of every LittleFS case at seed 0x20261018. */
static void test_pruning_keeps_the_first_violation_of_each_littlefs_case(void)
{
    assert_pruning_keeps_the_first_violation_of_each_case(littlefs_scan_target(), &littlefs_config,
                                                          3U);
}

/* Pruning keeps the first violation of every Zephyr NVS case at seed 0x20261018. */
static void test_pruning_keeps_the_first_violation_of_each_zephyr_nvs_case(void)
{
    assert_pruning_keeps_the_first_violation_of_each_case(zephyr_nvs_scan_target(),
                                                          &zephyr_nvs_config, 2U);
}

/* A run limit below the size of the tree stops the case before it completes. */
static void test_run_limit_stops_an_incomplete_case(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t cut = first_program_index(target, &littlefs_config);
    const struct explore_limits unlimited = {0U, 4096U, false};
    const struct explore_limits one_run = {0U, 1U, false};
    struct explore_case_result full = explore_or_fail(target, &littlefs_config, cut, unlimited);
    struct explore_case_result limited = explore_or_fail(target, &littlefs_config, cut, one_run);

    TEST_ASSERT_EQUAL_UINT64(4U, full.run_count);
    TEST_ASSERT_EQUAL_UINT64(1U, limited.run_count);
    TEST_ASSERT_FALSE(limited.complete);
    explore_case_result_destroy(&full);
    explore_case_result_destroy(&limited);
}

/* With no value change allowed, the FlashDB cut 156 of seed 0x20261018 shows no partial value. */
static void test_flashdb_cut_without_value_changes_shows_no_violation(void)
{
    const struct scan_target *target = flashdb_scan_target();
    const struct explore_limits limits = {0U, 256U, true};
    struct explore_case_result result = explore_or_fail(target, &flashdb_config, 156U, limits);

    TEST_ASSERT_EQUAL_UINT64(0U, result.violating_run_count);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_NULL(result.details);
    TEST_ASSERT_EQUAL_UINT64(0U, result.first_violation_run);
    TEST_ASSERT_EQUAL_UINT(0U, result.violation_choice_count);
    TEST_ASSERT_NULL(result.violation_choices);
    explore_case_result_destroy(&result);
}

/* With two value changes allowed, the same cut shows the cut_partial_value violation. Its recorded
 * choices replay to the same rule. */
static void test_first_violation_records_choices_that_replay_to_the_same_rule(void)
{
    const struct scan_target *target = flashdb_scan_target();
    const struct explore_limits limits = {2U, 4096U, true};
    struct explore_case_result result = explore_or_fail(target, &flashdb_config, 156U, limits);
    struct choice_driver *replay = NULL;
    struct scan_deferred_result replayed = {0};

    /* Of the 44 runs of the walk, 10 violate a rule; the first violating run is run 14, and its
     * five choices are recorded. */
    TEST_ASSERT_EQUAL_UINT64(10U, result.violating_run_count);
    TEST_ASSERT_EQUAL_STRING("cut_partial_value", result.violation_rule);
    TEST_ASSERT_NOT_NULL(result.details);
    TEST_ASSERT_EQUAL_UINT64(14U, result.first_violation_run);
    TEST_ASSERT_EQUAL_UINT64(44U, result.run_count);
    TEST_ASSERT_EQUAL_UINT(5U, result.violation_choice_count);
    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_create_replay(result.violation_choices, result.violation_choice_count, &replay));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_deferred_case(target, &flashdb_config, 156U, 2U,
                                                                 replay, NULL, &replayed));
    TEST_ASSERT_EQUAL_STRING("cut_partial_value", replayed.violation_rule);
    choice_driver_destroy(replay);
    explore_case_result_destroy(&result);
}

/* A run limit equal to the run count of the full walk completes the case with the same runs. */
static void test_run_limit_equal_to_the_run_count_completes_the_case(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t cut = first_program_index(target, &littlefs_config);
    const struct explore_limits unlimited = {0U, 4096U, false};
    struct explore_case_result full = explore_or_fail(target, &littlefs_config, cut, unlimited);
    const struct explore_limits exact = {0U, full.run_count, false};
    struct explore_case_result limited = explore_or_fail(target, &littlefs_config, cut, exact);

    TEST_ASSERT_TRUE(full.complete);
    TEST_ASSERT_EQUAL_UINT64(4U, full.run_count);
    TEST_ASSERT_TRUE(limited.complete);
    TEST_ASSERT_EQUAL_UINT64(full.run_count, limited.run_count);
    explore_case_result_destroy(&full);
    explore_case_result_destroy(&limited);
}

/* A run limit one below the run count of the full walk stops the case before it completes. */
static void test_run_limit_one_below_the_run_count_stops_the_case(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t cut = first_program_index(target, &littlefs_config);
    const struct explore_limits unlimited = {0U, 4096U, false};
    struct explore_case_result full = explore_or_fail(target, &littlefs_config, cut, unlimited);
    const struct explore_limits below = {0U, full.run_count - 1U, false};
    struct explore_case_result limited = explore_or_fail(target, &littlefs_config, cut, below);

    TEST_ASSERT_EQUAL_UINT64(4U, full.run_count);
    TEST_ASSERT_FALSE(limited.complete);
    TEST_ASSERT_EQUAL_UINT64(full.run_count - 1U, limited.run_count);
    explore_case_result_destroy(&full);
    explore_case_result_destroy(&limited);
}

/* The largest run limit completes a case in the same runs as the smaller limit does. */
static void test_largest_run_limit_completes_the_case_like_a_smaller_one(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t cut = first_program_index(target, &littlefs_config);
    const struct explore_limits unlimited = {0U, 4096U, false};
    struct explore_case_result full = explore_or_fail(target, &littlefs_config, cut, unlimited);
    const struct explore_limits largest = {0U, UINT64_MAX, false};
    struct explore_case_result result = explore_or_fail(target, &littlefs_config, cut, largest);

    TEST_ASSERT_TRUE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(full.run_count, result.run_count);
    explore_case_result_destroy(&full);
    explore_case_result_destroy(&result);
}

/* The largest value-change budget is accepted. The case completes in the six runs of its tree,
 * which is below the run limit of 64. */
static void test_largest_value_change_budget_is_accepted(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t cut = first_program_index(target, &littlefs_config);
    const struct explore_limits limits = {UINT32_MAX, 64U, false};
    struct explore_case_result result = explore_or_fail(target, &littlefs_config, cut, limits);

    TEST_ASSERT_EQUAL_UINT64(6U, result.run_count);
    explore_case_result_destroy(&result);
}

/* The last program operation of the update is explored. */
static void test_last_program_operation_is_explored(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t last = last_program_index(target, &littlefs_config);
    const struct explore_limits limits = {0U, 4096U, true};
    struct explore_case_result result = explore_or_fail(target, &littlefs_config, last, limits);

    TEST_ASSERT_EQUAL_UINT64(4U, result.run_count);
    explore_case_result_destroy(&result);
}

/* The index after the last program operation is not a program operation, so the case is refused. */
static void test_index_after_the_last_program_operation_is_refused(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t after_last = last_program_index(target, &littlefs_config) + 1U;
    const struct explore_limits limits = {0U, 4096U, true};
    struct explore_case_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_case(target, &littlefs_config, after_last, &limits, &result));
}

static void test_result_destroy_accepts_a_result_without_choices(void)
{
    struct explore_case_result result = {0};
    explore_case_result_destroy(&result);
    explore_case_result_destroy(NULL);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_limits_need_at_least_one_run_and_arguments_are_checked);
    RUN_TEST(test_a_fully_explored_case_counts_its_runs_and_states);
    RUN_TEST(test_pruning_keeps_the_first_violation_of_flashdb_cut_163);
    RUN_TEST(test_pruning_keeps_the_first_violation_of_each_littlefs_case);
    RUN_TEST(test_pruning_keeps_the_first_violation_of_each_zephyr_nvs_case);
    RUN_TEST(test_run_limit_stops_an_incomplete_case);
    RUN_TEST(test_flashdb_cut_without_value_changes_shows_no_violation);
    RUN_TEST(test_first_violation_records_choices_that_replay_to_the_same_rule);
    RUN_TEST(test_result_destroy_accepts_a_result_without_choices);
    RUN_TEST(test_run_limit_equal_to_the_run_count_completes_the_case);
    RUN_TEST(test_run_limit_one_below_the_run_count_stops_the_case);
    RUN_TEST(test_largest_run_limit_completes_the_case_like_a_smaller_one);
    RUN_TEST(test_largest_value_change_budget_is_accepted);
    RUN_TEST(test_last_program_operation_is_explored);
    RUN_TEST(test_index_after_the_last_program_operation_is_refused);
    return UNITY_END();
}
