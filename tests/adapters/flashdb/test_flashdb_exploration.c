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

/* Acceptance of the lazy exploration on FlashDB, at the two cuts of the FlashDB recovery double
 * read: cut 156 with seed 0x20261018, and cut 163 with seed 0x20261020. The geometry is
 * 16x4096-prog1, so each interrupted unit is one byte. With no value changes, the exploration finds
 * no cut_partial_value violation. With two value changes, the first violating run of each case
 * reports the rule below, and its choices replay to the same rule. The first violating run at cut
 * 163 is mount_divergence: the unpruned walk gives it at run 32, and a pruned walk must give the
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
    struct scan_deferred_result replayed = {NULL, NULL, false, false};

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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_flashdb_cut_156_seed_0x20261018_finds_no_partial_value_without_value_changes);
    RUN_TEST(test_flashdb_cut_163_seed_0x20261020_finds_no_partial_value_without_value_changes);
    RUN_TEST(test_flashdb_cut_156_seed_0x20261018_finds_partial_value_with_two_value_changes);
    RUN_TEST(test_flashdb_cut_163_seed_0x20261020_finds_mount_divergence_with_two_value_changes);
    return UNITY_END();
}
