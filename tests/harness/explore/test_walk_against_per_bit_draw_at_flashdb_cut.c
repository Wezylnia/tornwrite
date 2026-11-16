/* The walk against the eager per-bit draw at one FlashDB cut.
 *
 * The cut is operation 156 of the FlashDB update at seed 0x20261018 on 16 sectors of 4096 bytes
 * with one-byte units. It interrupts a one-byte program whose only eligible bit is bit 5 of byte
 * 16. The walk draws the state of that byte at its first access: unchanged (0), programmed (1) or
 * unstable (2); an unstable byte then draws one value (0 or 1) at each read. With a settling
 * program, the update's completed program at operation 468 clears the byte's unstable mark, so the
 * byte is read three times: at operations 181, 193 and 465. The eager per-bit draw makes the same
 * draws in a different order: the completed-unit count (always 0 for a one-byte program), the
 * state of bit 5 (the same three states), then one value for each read.
 *
 * - With no value change allowed, the walk reaches no violation at the cut.
 * - With one value change allowed, the walk reaches the violation of the eager per-bit draw.
 * - The eager per-bit draw, replayed with the walk's choices of that violation, gives the same rule
 *   and details, so that run of the walk is a run of the per-bit draw. */

#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <explore/explore.h>
#include <flashdb_kv/scan_target.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#define FLASHDB_CUT_OPERATION 156U
#define RUN_LIMIT             4096U
#define MIXED_BYTE_BOUND      1U
#define ONE_VALUE_CHANGE      1U
#define NO_VALUE_CHANGE       0U
#define VIOLATION_RULE        "cut_partial_value"
#define VIOLATION_DETAILS     "recovered state is neither complete update state"

/* FlashDB in 16 sectors of 4096 bytes with one-byte units, with a settling program and one mixed
 * byte. */
static const struct scan_config flashdb_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .program_settles_unstable_bits = true,
    .max_mixed_bytes = MIXED_BYTE_BOUND,
};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Walks the cut without pruning, with a settling program, one mixed byte and `value_changes`. */
static struct explore_case_result walk_the_cut(uint32_t value_changes)
{
    const struct explore_limits limits = {value_changes,    RUN_LIMIT, false, true,
                                          MIXED_BYTE_BOUND, 0U,        false};
    struct explore_case_result result = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_case(flashdb_scan_target(), &flashdb_config,
                                                       FLASHDB_CUT_OPERATION, &limits, &result));
    return result;
}

/* The tree has one run for the unchanged state, one for the programmed state, and two for the
 * unstable state: its first read draws 0 or 1 and, with no change allowed, every later read keeps
 * that value. None of the four runs violates a rule. The walk reaches 3 states at its checkpoint;
 * that count is the walk's own. */
static void test_walk_without_value_changes_finds_no_violation_at_the_cut(void)
{
    struct explore_case_result result = walk_the_cut(NO_VALUE_CHANGE);

    TEST_ASSERT_TRUE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(4U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(3U, result.state_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.first_violation_run);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_NULL(result.violation_choices);
    explore_case_result_destroy(&result);
}

/* With one change allowed, the unstable state has the run with the reads 0, 0, 1: the byte reads 0
 * twice and then 1, which is one change. The walk is depth first, so the unchanged run, the
 * programmed run, and the unstable run with the reads 0, 0, 0 come before it: it is the fourth run.
 * The walk makes 13 runs in 4 states and two of them violate. Those counts are the walk's own: the
 * number of reads of the byte on a path depends on the values that its earlier reads returned. */
static void test_walk_with_one_value_change_reaches_the_violation_at_the_cut(void)
{
    static const uint32_t choices[4] = {2U, 0U, 0U, 1U};
    struct explore_case_result result = walk_the_cut(ONE_VALUE_CHANGE);

    TEST_ASSERT_TRUE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(13U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(4U, result.state_count);
    TEST_ASSERT_EQUAL_UINT64(2U, result.violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(4U, result.first_violation_run);
    TEST_ASSERT_EQUAL_STRING(VIOLATION_RULE, result.violation_rule);
    TEST_ASSERT_EQUAL_STRING(VIOLATION_DETAILS, result.details);
    TEST_ASSERT_EQUAL_UINT(4U, result.violation_choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(choices, result.violation_choices, 4U);
    explore_case_result_destroy(&result);
}

/* The walk's choices are the state of the byte (2, unstable) and the reads 0, 0, 1. The eager
 * per-bit draw takes the completed-unit count first, which is 0, so the same run of the per-bit
 * draw is the sequence 0, 2, 0, 0, 1. */
static void test_per_bit_replay_of_the_walk_violation_gives_the_same_rule_and_details(void)
{
    static const uint32_t per_bit_choices[5] = {0U, 2U, 0U, 0U, 1U};
    struct choice_driver *driver = NULL;
    struct scan_replay_result eager = {0};

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(per_bit_choices, 5U, &driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_torn_program_case(flashdb_scan_target(), &flashdb_config,
                                                     FLASHDB_CUT_OPERATION, driver, &eager));
    TEST_ASSERT_TRUE(eager.cut_triggered);
    TEST_ASSERT_FALSE(eager.choices_exhausted);
    TEST_ASSERT_FALSE(eager.choice_rejected);
    TEST_ASSERT_EQUAL_STRING(VIOLATION_RULE, eager.violation_rule);
    TEST_ASSERT_EQUAL_STRING(VIOLATION_DETAILS, eager.details);
    choice_driver_destroy(driver);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_walk_without_value_changes_finds_no_violation_at_the_cut);
    RUN_TEST(test_walk_with_one_value_change_reaches_the_violation_at_the_cut);
    RUN_TEST(test_per_bit_replay_of_the_walk_violation_gives_the_same_rule_and_details);
    return UNITY_END();
}
