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

/* The layouts below are 16x4096-prog1 at seed 0x20261018. The LittleFS update programs at the
 * operations 33, 35 and 117, and the Zephyr NVS update at 810 and 811.
 *
 * A cut of a one-byte program leaves one deferred byte. Its first access draws one of three states:
 * unchanged (0), programmed (1) or unstable (2). The first two give one run each. The unstable
 * state gives one run for each sequence of read values with at most the bounded number of value
 * changes: when the byte is read n times on every path, 2 times the sum of C(n - 1, d) over d up to
 * the bound. With no change allowed, a tree has 1 + 1 + 2 = 4 runs. The checkpoint states of the
 * unstable branch differ by the byte's last read value and by its value-change count. */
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

/* Returns the first program operation of the LittleFS update of `config`, 33. */
static uint64_t first_program_index(const struct scan_target *target,
                                    const struct scan_config *config)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_list_program_targets(target, config, &indices, &count));
    TEST_ASSERT_EQUAL_UINT(3U, count);
    const uint64_t first = indices[0];
    free(indices);
    TEST_ASSERT_EQUAL_UINT64(33U, first);
    return first;
}

/* Returns the last program operation of the LittleFS update of `config`, 117. */
static uint64_t last_program_index(const struct scan_target *target,
                                   const struct scan_config *config)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_list_program_targets(target, config, &indices, &count));
    TEST_ASSERT_EQUAL_UINT(3U, count);
    const uint64_t last = indices[count - 1U];
    free(indices);
    TEST_ASSERT_EQUAL_UINT64(117U, last);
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

/* The exact outcome of a complete walk: its counts and its first violation. A walk without a
 * violation has a NULL rule and details and no choices. */
struct walk_outcome {
    uint64_t run_count;
    uint64_t pruned_run_count;
    uint64_t state_count;
    uint64_t violating_run_count;
    uint64_t first_violation_run;
    const char *violation_rule;
    const char *details;
    const uint32_t *choices;
    size_t choice_count;
};

/* Checks that `actual` is the complete walk `expected`. */
static void assert_walk(const struct walk_outcome *expected,
                        const struct explore_case_result *actual)
{
    TEST_ASSERT_TRUE(actual->complete);
    TEST_ASSERT_EQUAL_UINT64(expected->run_count, actual->run_count);
    TEST_ASSERT_EQUAL_UINT64(expected->pruned_run_count, actual->pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(expected->state_count, actual->state_count);
    TEST_ASSERT_EQUAL_UINT64(expected->violating_run_count, actual->violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(expected->first_violation_run, actual->first_violation_run);
    TEST_ASSERT_EQUAL_STRING(expected->violation_rule, actual->violation_rule);
    TEST_ASSERT_EQUAL_STRING(expected->details, actual->details);
    TEST_ASSERT_EQUAL_UINT(expected->choice_count, actual->violation_choice_count);
    for (size_t index = 0U; index < expected->choice_count; ++index) {
        TEST_ASSERT_EQUAL_UINT32(expected->choices[index], actual->violation_choices[index]);
    }
}

/* Explores the case at `cut_operation_index` with two value changes, without and with pruning, and
 * checks each walk against its expected outcome. */
static void assert_walks_without_and_with_pruning(const struct scan_target *target,
                                                  const struct scan_config *config,
                                                  uint64_t cut_operation_index,
                                                  const struct walk_outcome *unpruned,
                                                  const struct walk_outcome *pruned)
{
    const struct explore_limits without_pruning = {2U, 4096U, false, false, 0U, 0U, false};
    const struct explore_limits with_pruning = {2U, 4096U, true, false, 0U, 0U, false};
    struct explore_case_result unpruned_result =
        explore_or_fail(target, config, cut_operation_index, without_pruning);
    struct explore_case_result pruned_result =
        explore_or_fail(target, config, cut_operation_index, with_pruning);

    assert_walk(unpruned, &unpruned_result);
    assert_walk(pruned, &pruned_result);
    explore_case_result_destroy(&unpruned_result);
    explore_case_result_destroy(&pruned_result);
}

static void test_limits_need_at_least_one_run_and_arguments_are_checked(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t cut = first_program_index(target, &littlefs_config);
    const struct explore_limits no_runs = {0U, 0U, true, false, 0U, 0U, false};
    const struct explore_limits one_run = {0U, 1U, true, false, 0U, 0U, false};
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

/* The cut at 33 with no value change: the 4 runs of the tree end in 4 different checkpoint states
 * (unchanged, programmed, and unstable with a first read of 0 or of 1), so pruning stops none. */
static void test_a_fully_explored_case_counts_its_runs_and_states(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t cut = first_program_index(target, &littlefs_config);
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    struct explore_case_result result = explore_or_fail(target, &littlefs_config, cut, limits);

    TEST_ASSERT_TRUE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(4U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(4U, result.state_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.pruned_run_count);
    explore_case_result_destroy(&result);
}

/* The choices of the first violation at FlashDB cut 163 with two value changes: the unstable state
 * of the cut byte, nine reads of 0, a tenth of 1 and an eleventh of 0. The violation is
 * mount_divergence. It needs a draw after the checkpoint, so a walk that skips the continuations of
 * a state does not reach it. */
static const uint32_t flashdb_cut_163_first_violation_choices[] = {2U, 0U, 0U, 0U, 0U, 0U,
                                                                   0U, 0U, 0U, 0U, 1U, 0U};

/* FlashDB cut 163, two value changes. Both walks reach the same 14 states and find the violation
 * above first, at run 32 of the depth-first order. Pruning stops 30 runs at states that runs with
 * other choices reached first, so the walk makes 164 runs instead of 218, and 24 of them violate a
 * rule instead of 36. */
static void test_pruning_keeps_the_first_violation_of_flashdb_cut_163(void)
{
    static const struct walk_outcome unpruned = {218U,
                                                 0U,
                                                 14U,
                                                 36U,
                                                 32U,
                                                 "mount_divergence",
                                                 "second cold mount differs from the first",
                                                 flashdb_cut_163_first_violation_choices,
                                                 12U};
    static const struct walk_outcome pruned = {164U,
                                               30U,
                                               14U,
                                               24U,
                                               32U,
                                               "mount_divergence",
                                               "second cold mount differs from the first",
                                               flashdb_cut_163_first_violation_choices,
                                               12U};

    assert_walks_without_and_with_pruning(flashdb_scan_target(), &flashdb_config, 163U, &unpruned,
                                          &pruned);
}

/* LittleFS, two value changes, no violation. The byte that the cut at 33 leaves is read twice, and
 * the byte of 35 or of 117 seven times, so the unpruned trees have 2 * (1 + 1) + 2 = 6 and
 * 2 * (1 + 6 + 15) + 2 = 46 runs. One read of the byte at 33 comes before the checkpoint, so that
 * walk reaches 2 + 2 = 4 states; the walks of 35 and 117 reach 2 + 2 * 3 = 8, with a last value of
 * 0 or 1 and 0 to 2 changes. Pruning stops 2 runs of each of these two walks, which then make 38
 * runs. */
static void test_pruning_keeps_the_outcome_of_each_littlefs_case(void)
{
    static const struct walk_outcome cut_33 = {6U, 0U, 4U, 0U, 0U, NULL, NULL, NULL, 0U};
    static const struct walk_outcome unpruned = {46U, 0U, 8U, 0U, 0U, NULL, NULL, NULL, 0U};
    static const struct walk_outcome pruned = {38U, 2U, 8U, 0U, 0U, NULL, NULL, NULL, 0U};

    assert_walks_without_and_with_pruning(littlefs_scan_target(), &littlefs_config, 33U, &cut_33,
                                          &cut_33);
    assert_walks_without_and_with_pruning(littlefs_scan_target(), &littlefs_config, 35U, &unpruned,
                                          &pruned);
    assert_walks_without_and_with_pruning(littlefs_scan_target(), &littlefs_config, 117U, &unpruned,
                                          &pruned);
}

/* The choices of the first violation at Zephyr NVS cut 810 with two value changes: the unstable
 * state, 21 reads of 0, a 22nd read of 1 and a 23rd of 0. */
static const uint32_t nvs_cut_810_first_violation_choices[] = {
    2U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U, 0U};

/* Zephyr NVS, two value changes. The byte that the cut at 811 leaves is read nine times, so the
 * unpruned tree has 2 * (1 + 8 + 28) + 2 = 76 runs; pruning stops 8 of them, and the walk makes 56.
 * The reads of the byte at 810 differ in number between paths, and its unpruned tree has 511 runs.
 * Its first violation is run 4 in both walks: runs 1 to 3 are the unchanged state, the programmed
 * state and the unstable state with its 22 reads at 0, and run 4 reads 1 at the 22nd read and 0 at
 * a 23rd, after which the store cannot write, read back and remove the probe key. Pruning stops 106
 * runs of 810, whose walk then makes 295 runs, 107 of them violating instead of 277. Both cuts
 * reach 8 states. */
static void test_pruning_keeps_the_outcome_of_each_zephyr_nvs_case(void)
{
    static const struct walk_outcome unpruned_810 = {
        511U,
        0U,
        8U,
        277U,
        4U,
        "recovery_not_writable",
        "store could not write, read back and remove the probe key",
        nvs_cut_810_first_violation_choices,
        24U};
    static const struct walk_outcome pruned_810 = {
        295U,
        106U,
        8U,
        107U,
        4U,
        "recovery_not_writable",
        "store could not write, read back and remove the probe key",
        nvs_cut_810_first_violation_choices,
        24U};
    static const struct walk_outcome unpruned_811 = {76U, 0U, 8U, 0U, 0U, NULL, NULL, NULL, 0U};
    static const struct walk_outcome pruned_811 = {56U, 8U, 8U, 0U, 0U, NULL, NULL, NULL, 0U};

    assert_walks_without_and_with_pruning(zephyr_nvs_scan_target(), &zephyr_nvs_config, 810U,
                                          &unpruned_810, &pruned_810);
    assert_walks_without_and_with_pruning(zephyr_nvs_scan_target(), &zephyr_nvs_config, 811U,
                                          &unpruned_811, &pruned_811);
}

/* The tree of the cut at 33 with no value change has 4 runs; a limit of one run stops it after the
 * first. */
static void test_run_limit_stops_an_incomplete_case(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t cut = first_program_index(target, &littlefs_config);
    const struct explore_limits unlimited = {0U, 4096U, false, false, 0U, 0U, false};
    const struct explore_limits one_run = {0U, 1U, false, false, 0U, 0U, false};
    struct explore_case_result full = explore_or_fail(target, &littlefs_config, cut, unlimited);
    struct explore_case_result limited = explore_or_fail(target, &littlefs_config, cut, one_run);

    TEST_ASSERT_EQUAL_UINT64(4U, full.run_count);
    TEST_ASSERT_EQUAL_UINT64(1U, limited.run_count);
    TEST_ASSERT_FALSE(limited.complete);
    explore_case_result_destroy(&full);
    explore_case_result_destroy(&limited);
}

/* With no value change allowed, the FlashDB cut 156 of seed 0x20261018 shows no partial value: its
 * tree has 4 runs in 4 states, and none of them violates a rule. */
static void test_flashdb_cut_without_value_changes_shows_no_violation(void)
{
    const struct scan_target *target = flashdb_scan_target();
    const struct explore_limits limits = {0U, 256U, true, false, 0U, 0U, false};
    struct explore_case_result result = explore_or_fail(target, &flashdb_config, 156U, limits);
    static const struct walk_outcome walk = {4U, 0U, 4U, 0U, 0U, NULL, NULL, NULL, 0U};

    assert_walk(&walk, &result);
    TEST_ASSERT_NULL(result.violation_choices);
    explore_case_result_destroy(&result);
}

/* FlashDB cut 156 with two value changes. The first violating run is run 14, with the choices 2, 0,
 * 0, 1, 0: the unstable state of the cut byte, two reads of 0, a third of 1 and a fourth of 0. The
 * walk makes 42 runs, one of them pruned, reaches 7 states, and 8 of its runs violate a rule. The
 * recorded choices replay to the same rule and details. */
static void test_first_violation_records_choices_that_replay_to_the_same_rule(void)
{
    static const uint32_t choices[5] = {2U, 0U, 0U, 1U, 0U};
    static const struct walk_outcome walk = {42U,
                                             1U,
                                             7U,
                                             8U,
                                             14U,
                                             "cut_partial_value",
                                             "recovered state is neither complete update state",
                                             choices,
                                             5U};
    const struct scan_target *target = flashdb_scan_target();
    const struct explore_limits limits = {2U, 4096U, true, false, 0U, 0U, false};
    struct explore_case_result result = explore_or_fail(target, &flashdb_config, 156U, limits);
    struct choice_driver *replay = NULL;
    struct scan_deferred_result replayed = {0};

    assert_walk(&walk, &result);
    TEST_ASSERT_EQUAL_INT(
        CHOICE_STATUS_OK,
        choice_create_replay(result.violation_choices, result.violation_choice_count, &replay));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_deferred_case(target, &flashdb_config, 156U, 2U,
                                                                 replay, NULL, &replayed));
    TEST_ASSERT_EQUAL_STRING("cut_partial_value", replayed.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state is neither complete update state", replayed.details);
    choice_driver_destroy(replay);
    explore_case_result_destroy(&result);
}

/* A run limit equal to the 4 runs of the tree of the cut at 33 with no value change completes the
 * case with the same runs. */
static void test_run_limit_equal_to_the_run_count_completes_the_case(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t cut = first_program_index(target, &littlefs_config);
    const struct explore_limits unlimited = {0U, 4096U, false, false, 0U, 0U, false};
    struct explore_case_result full = explore_or_fail(target, &littlefs_config, cut, unlimited);
    const struct explore_limits exact = {0U, full.run_count, false, false, 0U, 0U, false};
    struct explore_case_result limited = explore_or_fail(target, &littlefs_config, cut, exact);

    TEST_ASSERT_TRUE(full.complete);
    TEST_ASSERT_EQUAL_UINT64(4U, full.run_count);
    TEST_ASSERT_TRUE(limited.complete);
    TEST_ASSERT_EQUAL_UINT64(4U, limited.run_count);
    explore_case_result_destroy(&full);
    explore_case_result_destroy(&limited);
}

/* A run limit of 3, one below the 4 runs of the same tree, stops the case before it completes. */
static void test_run_limit_one_below_the_run_count_stops_the_case(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t cut = first_program_index(target, &littlefs_config);
    const struct explore_limits unlimited = {0U, 4096U, false, false, 0U, 0U, false};
    struct explore_case_result full = explore_or_fail(target, &littlefs_config, cut, unlimited);
    const struct explore_limits below = {0U, full.run_count - 1U, false, false, 0U, 0U, false};
    struct explore_case_result limited = explore_or_fail(target, &littlefs_config, cut, below);

    TEST_ASSERT_EQUAL_UINT64(4U, full.run_count);
    TEST_ASSERT_FALSE(limited.complete);
    TEST_ASSERT_EQUAL_UINT64(3U, limited.run_count);
    explore_case_result_destroy(&full);
    explore_case_result_destroy(&limited);
}

/* The largest run limit completes the tree of the cut at 33 in its 4 runs, as the smaller limit
 * does. */
static void test_largest_run_limit_completes_the_case_like_a_smaller_one(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t cut = first_program_index(target, &littlefs_config);
    const struct explore_limits unlimited = {0U, 4096U, false, false, 0U, 0U, false};
    struct explore_case_result full = explore_or_fail(target, &littlefs_config, cut, unlimited);
    const struct explore_limits largest = {0U, UINT64_MAX, false, false, 0U, 0U, false};
    struct explore_case_result result = explore_or_fail(target, &littlefs_config, cut, largest);

    TEST_ASSERT_TRUE(full.complete);
    TEST_ASSERT_EQUAL_UINT64(4U, full.run_count);
    TEST_ASSERT_TRUE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(4U, result.run_count);
    explore_case_result_destroy(&full);
    explore_case_result_destroy(&result);
}

/* The largest value-change budget is accepted. With no bound on the changes, the tree of the cut at
 * 33 holds every sequence of the two reads of its unstable byte, 2 * 2 + 2 = 6 runs, below the run
 * limit of 64, so the case completes. */
static void test_largest_value_change_budget_is_accepted(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t cut = first_program_index(target, &littlefs_config);
    const struct explore_limits limits = {UINT32_MAX, 64U, false, false, 0U, 0U, false};
    struct explore_case_result result = explore_or_fail(target, &littlefs_config, cut, limits);

    TEST_ASSERT_TRUE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(6U, result.run_count);
    explore_case_result_destroy(&result);
}

/* The last program operation of the update, 117, is explored: with no value change its tree has 4
 * runs. */
static void test_last_program_operation_is_explored(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t last = last_program_index(target, &littlefs_config);
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    struct explore_case_result result = explore_or_fail(target, &littlefs_config, last, limits);

    TEST_ASSERT_TRUE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(4U, result.run_count);
    explore_case_result_destroy(&result);
}

/* The index after the last program operation is not a program operation, so the case is refused. */
static void test_index_after_the_last_program_operation_is_refused(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const uint64_t after_last = last_program_index(target, &littlefs_config) + 1U;
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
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

/* The format function of the LittleFS target, and a count of its calls, which the counting target
 * forwards to it. */
static enum scan_status (*littlefs_format_and_mount)(void *adapter);
static uint32_t format_count;

static enum scan_status counting_format_and_mount(void *adapter)
{
    ++format_count;
    return littlefs_format_and_mount(adapter);
}

/* The four runs of the LittleFS case at operation 33 are made on one formatted flash: the flash is
 * formatted once for the case, and each run only restarts the library on the state the case holds.
 * The count is exact, whatever the number of runs. */
static void test_a_case_formats_the_flash_once_however_many_runs_it_makes(void)
{
    struct scan_target counting = *littlefs_scan_target();
    littlefs_format_and_mount = counting.format_and_mount;
    counting.format_and_mount = counting_format_and_mount;
    format_count = 0U;
    const struct scan_preload_plan plan = {.reached = true, .filler_put_count = 0U};
    const struct explore_limits limits = {0U, 4096U, true, false, 0U, 0U, false};
    struct explore_case_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_case_watched(&counting, &littlefs_config, &plan,
                                                               33U, &limits, NULL, &result));
    TEST_ASSERT_TRUE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(4U, result.run_count);
    TEST_ASSERT_EQUAL_UINT32(1U, format_count);
    explore_case_result_destroy(&result);
}

/* With the settle switch, the completed program of FlashDB cut 156 settles the unstable bits it
 * reaches. The case then makes 26 runs in 6 states, 2 of them pruned, and 6 violating runs, with
 * its first violation at run 4. Without the switch the same cut makes 42 runs in 7 states, 8
 * violating runs, and its first violation at run 14. The values are those of run_exploration on
 * this configuration with the word settle. */
static void test_settle_switch_changes_the_runs_of_flashdb_cut_156(void)
{
    const struct explore_limits limits = {2U, 4096U, true, true, 0U, 0U, false};
    struct explore_case_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_case(flashdb_scan_target(), &flashdb_config, 156U,
                                                       &limits, &result));
    TEST_ASSERT_EQUAL_UINT64(26U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(2U, result.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(6U, result.state_count);
    TEST_ASSERT_EQUAL_UINT64(6U, result.violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(4U, result.first_violation_run);
    TEST_ASSERT_TRUE(result.complete);
    TEST_ASSERT_EQUAL_STRING("cut_partial_value", result.violation_rule);
    explore_case_result_destroy(&result);
}

static enum scan_status ignore_begin_run(void *context, uint64_t run_number)
{
    (void)context;
    (void)run_number;
    return SCAN_STATUS_OK;
}

static void ignore_operation(void *context, const struct fsim_device *device,
                             uint64_t operation_index, enum fsim_trace_operation operation,
                             uint64_t address_bytes, uint64_t length_bytes, uint32_t instance)
{
    (void)context;
    (void)device;
    (void)operation_index;
    (void)operation;
    (void)address_bytes;
    (void)length_bytes;
    (void)instance;
}

static enum scan_status ignore_end_run(void *context, uint64_t run_number, const uint32_t *choices,
                                       size_t choice_count)
{
    (void)context;
    (void)run_number;
    (void)choices;
    (void)choice_count;
    return SCAN_STATUS_OK;
}

static void ignore_run_outcome(void *context, uint64_t run_number, bool pruned,
                               const char *violation_rule)
{
    (void)context;
    (void)run_number;
    (void)pruned;
    (void)violation_rule;
}

/* The settle switch reaches the runs that a watch observes, as the double-read checks run them: the
 * watched walk of FlashDB cut 156 gives the outcome of the unwatched walk in
 * test_settle_switch_changes_the_runs_of_flashdb_cut_156. */
static void test_settle_switch_reaches_the_runs_that_a_watch_observes(void)
{
    const struct explore_limits limits = {2U, 4096U, true, true, 0U, 0U, false};
    const struct explore_run_watch watch = {.begin_run = ignore_begin_run,
                                            .operation = ignore_operation,
                                            .end_run = ignore_end_run,
                                            .run_outcome = ignore_run_outcome,
                                            .context = NULL};
    const struct scan_preload_plan plan = {.reached = true, .filler_put_count = 0U};
    struct explore_case_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_case_watched(flashdb_scan_target(), &flashdb_config, &plan, 156U,
                                               &limits, &watch, &result));
    TEST_ASSERT_EQUAL_UINT64(26U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(2U, result.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(6U, result.state_count);
    TEST_ASSERT_EQUAL_UINT64(6U, result.violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(4U, result.first_violation_run);
    explore_case_result_destroy(&result);
}

/* With the hold-reads switch, a read of an unstable byte keeps its last value. LittleFS cut 35 then
 * makes 6 runs in 4 states, with no pruned run and no violation, where the default makes 38 runs in
 * 8 states with 2 pruned. The values are those of run_exploration with the word hold-reads. */
static void test_hold_reads_switch_keeps_the_read_values_of_littlefs_cut_35(void)
{
    const struct explore_limits limits = {2U, 4096U, true, false, 0U, 0U, true};
    struct explore_case_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_case(littlefs_scan_target(), &littlefs_config,
                                                       35U, &limits, &result));
    TEST_ASSERT_EQUAL_UINT64(6U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(4U, result.state_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.violating_run_count);
    TEST_ASSERT_TRUE(result.complete);
    TEST_ASSERT_NULL(result.violation_rule);
    explore_case_result_destroy(&result);
}

/* A mixed-bytes bound of 1 lets a deferred byte with at least two deferred bits take the mixed
 * outcome. On LittleFS cut 35 the case then makes 68 runs in 38 states, 2 of them pruned, where the
 * default makes 38 runs in 8 states. The values are those of run_exploration with the word
 * mixed-bytes 1. */
static void test_mixed_bytes_bound_adds_the_mixed_states_of_littlefs_cut_35(void)
{
    const struct explore_limits limits = {2U, 4096U, true, false, 1U, 0U, false};
    struct explore_case_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_case(littlefs_scan_target(), &littlefs_config,
                                                       35U, &limits, &result));
    TEST_ASSERT_EQUAL_UINT64(68U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(2U, result.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(38U, result.state_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.violating_run_count);
    TEST_ASSERT_TRUE(result.complete);
    explore_case_result_destroy(&result);
}

/* The erase-deviations bound takes effect only where an interrupted erase resolves at first access.
 * An exploration cuts program operations, so no interrupted erase is explored, and LittleFS cut 35
 * makes the same 38 runs in 8 states as without the bound. This test guards that: it fails when an
 * explored case starts to change with the bound. */
static void test_erase_deviations_bound_leaves_the_runs_of_a_program_cut_unchanged(void)
{
    const struct explore_limits limits = {2U, 4096U, true, false, 0U, 1U, false};
    struct explore_case_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_case(littlefs_scan_target(), &littlefs_config,
                                                       35U, &limits, &result));
    TEST_ASSERT_EQUAL_UINT64(38U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(2U, result.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(8U, result.state_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.violating_run_count);
    explore_case_result_destroy(&result);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_settle_switch_changes_the_runs_of_flashdb_cut_156);
    RUN_TEST(test_settle_switch_reaches_the_runs_that_a_watch_observes);
    RUN_TEST(test_hold_reads_switch_keeps_the_read_values_of_littlefs_cut_35);
    RUN_TEST(test_mixed_bytes_bound_adds_the_mixed_states_of_littlefs_cut_35);
    RUN_TEST(test_erase_deviations_bound_leaves_the_runs_of_a_program_cut_unchanged);
    RUN_TEST(test_limits_need_at_least_one_run_and_arguments_are_checked);
    RUN_TEST(test_a_fully_explored_case_counts_its_runs_and_states);
    RUN_TEST(test_pruning_keeps_the_first_violation_of_flashdb_cut_163);
    RUN_TEST(test_pruning_keeps_the_outcome_of_each_littlefs_case);
    RUN_TEST(test_pruning_keeps_the_outcome_of_each_zephyr_nvs_case);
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
    RUN_TEST(test_a_case_formats_the_flash_once_however_many_runs_it_makes);
    return UNITY_END();
}
