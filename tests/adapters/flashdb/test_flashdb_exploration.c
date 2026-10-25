#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <explore/explore.h>
#include <flashdb_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "test_partition.h"

/* Acceptance of the lazy exploration on FlashDB, at the two cuts of the FlashDB recovery double
 * read: cut 156 with seed 0x20261018, and cut 163 with seed 0x20261020. The geometry is
 * 16x4096-prog1, so each interrupted unit is one byte. With no value changes, the exploration finds
 * no cut_partial_value violation. With two value changes, the first violating run of each case
 * reports the rule below, and its choices replay to the same rule. The first violating run at cut
 * 163 is mount_divergence: the unpruned walk gives it at run 32, and a pruned walk gives the
 * same first violation. */

static const struct scan_config seed_0x20261018_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

static const struct scan_config seed_0x20261020_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261020),
};

static const struct explore_limits no_value_changes = {
    .max_value_changes = 0U,
    .max_runs_per_case = 4096U,
    .prune_states = true,
};

static const struct explore_limits two_value_changes = {
    .max_value_changes = 2U,
    .max_runs_per_case = 4096U,
    .prune_states = true,
};

void setUp(void)
{
}

void tearDown(void)
{
}

static bool is_cut_partial_value(const char *rule)
{
    return rule != NULL && strcmp(rule, "cut_partial_value") == 0;
}

/* Explores the case at `cut_operation_index` and checks that the exploration completes without a
 * cut_partial_value violation. */
static void assert_no_partial_value_without_value_changes(const struct scan_config *config,
                                                          uint64_t cut_operation_index)
{
    struct explore_case_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_case(flashdb_scan_target(), config, cut_operation_index,
                                       &no_value_changes, &result));
    TEST_ASSERT_TRUE(result.complete);
    TEST_ASSERT_FALSE(is_cut_partial_value(result.violation_rule));
    explore_case_result_destroy(&result);
}

/* Explores the case at `cut_operation_index` and checks that the first violating run reports
 * `expected_rule`. It then replays the choices of that run through the deferred case, and checks
 * that the replay reports the same rule with the same value-change bound. */
static void assert_first_violation_replays_with_two_value_changes(const struct scan_config *config,
                                                                  uint64_t cut_operation_index,
                                                                  const char *expected_rule)
{
    struct explore_case_result result = {0};
    struct choice_driver *choices = NULL;
    struct scan_deferred_result replayed = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_case(flashdb_scan_target(), config, cut_operation_index,
                                       &two_value_changes, &result));
    TEST_ASSERT_EQUAL_STRING(expected_rule, result.violation_rule);
    TEST_ASSERT_NOT_NULL(result.violation_choices);

    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_create_replay(result.violation_choices, result.violation_choice_count, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(flashdb_scan_target(), config, cut_operation_index,
                                                 two_value_changes.max_value_changes, choices, NULL,
                                                 &replayed));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_STRING(expected_rule, replayed.violation_rule);
    explore_case_result_destroy(&result);
}

static void test_flashdb_cut_156_seed_0x20261018_finds_no_partial_value_without_value_changes(void)
{
    assert_no_partial_value_without_value_changes(&seed_0x20261018_config, 156U);
}

static void test_flashdb_cut_163_seed_0x20261020_finds_no_partial_value_without_value_changes(void)
{
    assert_no_partial_value_without_value_changes(&seed_0x20261020_config, 163U);
}

static void test_flashdb_cut_156_seed_0x20261018_finds_partial_value_with_two_value_changes(void)
{
    assert_first_violation_replays_with_two_value_changes(&seed_0x20261018_config, 156U,
                                                          "cut_partial_value");
}

static void test_flashdb_cut_163_seed_0x20261020_finds_mount_divergence_with_two_value_changes(void)
{
    assert_first_violation_replays_with_two_value_changes(&seed_0x20261020_config, 163U,
                                                          "mount_divergence");
}

/* Cut 160 with seed 0x20261020 tears the 20-byte header program of the update's new record at
 * address 0x44, from its magic word to its value length. The seed's torn driver completes 11 of its
 * 20 one-byte units, and the exploration with that one count finds no violation in 294 runs and 8
 * states, as the comparison of the eager and lazy drivers recorded for this case.
 *
 * With the completed units chosen, the walk runs the counts in increasing order and stops at its
 * limit of 4096 runs, so the case is not complete. Count 0 violates no rule, and neither do the
 * states 0 and 1 of the interrupted byte 0x45 at count 1. The first violating run, run 133, has the
 * choices 1, 2, 0, 1, 0:
 * - 1: the program completes one unit, so 0x44 holds 0x4b and the magic word is incomplete;
 * - 2: byte 0x45 is unstable;
 * - 0: the walk of read_sector_info (fdb_kvdb.c line 474) reads it as 0 and finds no record at
 *   0x40;
 * - 1: _fdb_continue_ff_addr (fdb_utils.c line 197) reads it as 1, so the free space starts at
 * 0x45, and move_kv writes the copy of the old record there (fdb_kvdb.c lines 1041 and 1052);
 * - 0: every later read sees the copy's status byte as 0x37, which _fdb_get_status decodes as
 *   ERR_HDR, so the get finds no value.
 * Of the 4096 runs, 110 violate a rule, and the runs reach 131 distinct checkpoint states. */
static void test_flashdb_cut_160_seed_0x20261020_finds_partial_value_only_with_chosen_units(void)
{
    struct explore_case_result seeded = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_case(flashdb_scan_target(), &seed_0x20261020_config, 160U,
                                       &two_value_changes, &seeded));
    TEST_ASSERT_TRUE(seeded.complete);
    TEST_ASSERT_EQUAL_UINT64(294U, seeded.run_count);
    TEST_ASSERT_EQUAL_UINT64(8U, seeded.state_count);
    TEST_ASSERT_EQUAL_UINT64(0U, seeded.violating_run_count);
    TEST_ASSERT_NULL(seeded.violation_rule);
    explore_case_result_destroy(&seeded);

    struct scan_config chosen = seed_0x20261020_config;
    chosen.choose_completed_units = true;
    struct explore_case_result result = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_case(flashdb_scan_target(), &chosen, 160U,
                                                       &two_value_changes, &result));
    static const uint32_t expected_choices[5] = {1U, 2U, 0U, 1U, 0U};
    TEST_ASSERT_EQUAL_STRING("cut_partial_value", result.violation_rule);
    TEST_ASSERT_EQUAL_size_t(5U, result.violation_choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected_choices, result.violation_choices, 5U);
    TEST_ASSERT_EQUAL_UINT64(133U, result.first_violation_run);
    TEST_ASSERT_EQUAL_UINT64(4096U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(131U, result.state_count);
    TEST_ASSERT_EQUAL_UINT64(110U, result.violating_run_count);
    TEST_ASSERT_FALSE(result.complete);

    struct choice_driver *choices = NULL;
    struct scan_deferred_result replayed = {0};
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(expected_choices, 5U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(flashdb_scan_target(), &chosen, 160U,
                                                 two_value_changes.max_value_changes, choices, NULL,
                                                 &replayed));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_STRING("cut_partial_value", replayed.violation_rule);
    TEST_ASSERT_EQUAL_UINT64(1U, replayed.completed_unit_count);
    explore_case_result_destroy(&result);
}

static const struct test_entry tests[] = {
    TEST_ENTRY(test_flashdb_cut_156_seed_0x20261018_finds_no_partial_value_without_value_changes),
    TEST_ENTRY(test_flashdb_cut_163_seed_0x20261020_finds_no_partial_value_without_value_changes),
    TEST_ENTRY(test_flashdb_cut_156_seed_0x20261018_finds_partial_value_with_two_value_changes),
    TEST_ENTRY(test_flashdb_cut_163_seed_0x20261020_finds_mount_divergence_with_two_value_changes),
    TEST_ENTRY(test_flashdb_cut_160_seed_0x20261020_finds_partial_value_only_with_chosen_units),
};

int main(int argc, char **argv)
{
    UNITY_BEGIN();
    run_selected_tests(argc, argv, tests, sizeof(tests) / sizeof(tests[0]));
    return UNITY_END();
}
