#include <stddef.h>
#include <stdint.h>

#include <flashdb_kv/scan_target.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <shrink/shrink.h>
#include <unity.h>

/* The replay callback and the shrinking are tested on the recorded FlashDB torn-program case of
 * the seed 0x20261018 at operation 156 (tests/regressions/flashdb), whose recorded choice sequence
 * is 0,2,0,1,1,0,0 and whose violation is cut_partial_value. Every status of the replay callback is
 * returned by a test below.
 *
 * Replays of that case with replay_scan (flashdb 16x4096-prog1 0x20261018 torn_program 156 ...):
 *   0,2,0,1,1,0,0  cut_partial_value, choices not exhausted: the case consumes 7 choices.
 *   0,0,0,1,1,0,0  none: draw 1, the unstable bit, is needed.
 *   0,2,0,0,1,0,0  cut_partial_value: draw 3 can be zeroed.
 *   0,2,0,0,0,0,0  none: draw 4 is needed.
 *   0,2,0,0,1,0    cut_partial_value with choices exhausted: no trailing draw can go.
 *   0              no violation reported, choices exhausted, and the library rejects the update. */

#define RULE "cut_partial_value"

static const struct scan_config flashdb_config = {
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

/* The torn-program case at operation 156. */
static struct shrink_scan_case torn_program_case(void)
{
    struct shrink_scan_case scan_case = {.target = flashdb_scan_target(),
                                         .config = &flashdb_config,
                                         .fault_model = SCAN_FAULT_TORN_PROGRAM,
                                         .cut_operation_index = 156U};
    return scan_case;
}

static void test_replay_reports_the_rule_of_the_recorded_case(void)
{
    static const uint32_t choices[7] = {0U, 2U, 0U, 1U, 1U, 0U, 0U};
    struct shrink_scan_case scan_case = torn_program_case();
    struct shrink_outcome outcome = {NULL, true};

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_replay_scan_case(&scan_case, choices, 7U, &outcome));
    TEST_ASSERT_EQUAL_STRING(RULE, outcome.violation_rule);
    TEST_ASSERT_FALSE(outcome.choices_exhausted);
}

static void test_replay_reports_no_rule_for_a_case_that_recovers_completely(void)
{
    static const uint32_t choices[7] = {0U, 0U, 0U, 1U, 1U, 0U, 0U};
    struct shrink_scan_case scan_case = torn_program_case();
    struct shrink_outcome outcome = {RULE, true};

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_replay_scan_case(&scan_case, choices, 7U, &outcome));
    TEST_ASSERT_NULL(outcome.violation_rule);
    TEST_ASSERT_FALSE(outcome.choices_exhausted);
}

/* A sequence one draw short makes the case ask for a choice that is not there. The case still
 * reports the rule of its recovered state, and the outcome says that its choices ran out. */
static void test_replay_reports_exhausted_choices_beside_the_rule_of_a_short_sequence(void)
{
    static const uint32_t choices[6] = {0U, 2U, 0U, 0U, 1U, 0U};
    struct shrink_scan_case scan_case = torn_program_case();
    struct shrink_outcome outcome = {NULL, false};

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_replay_scan_case(&scan_case, choices, 6U, &outcome));
    TEST_ASSERT_EQUAL_STRING(RULE, outcome.violation_rule);
    TEST_ASSERT_TRUE(outcome.choices_exhausted);
}

/* With one draw the case makes its first choice, the completed units, and then runs out of choices,
 * the library rejects the update, and scan_replay_case returns an error status. The callback
 * reports the exhausted choices and no rule, because a sequence that is too short is an outcome of
 * shrinking, not a failure. */
static void test_replay_reports_exhausted_choices_when_the_library_rejects_the_update(void)
{
    static const uint32_t one_draw[1] = {0U};
    struct shrink_scan_case scan_case = torn_program_case();
    struct shrink_outcome outcome = {RULE, false};

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_replay_scan_case(&scan_case, one_draw, 1U, &outcome));
    TEST_ASSERT_NULL(outcome.violation_rule);
    TEST_ASSERT_TRUE(outcome.choices_exhausted);
    outcome = (struct shrink_outcome){RULE, false};
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_replay_scan_case(&scan_case, NULL, 0U, &outcome));
    TEST_ASSERT_NULL(outcome.violation_rule);
    TEST_ASSERT_TRUE(outcome.choices_exhausted);
}

/* A case that cannot run at all is an error, not an outcome: cut index 0 is invalid, and operation
 * 156 of the update is a program, so a torn erase there is refused. */
static void test_replay_returns_an_error_for_a_case_that_cannot_run(void)
{
    static const uint32_t choices[7] = {0U, 2U, 0U, 1U, 1U, 0U, 0U};
    struct shrink_scan_case zero_cut = torn_program_case();
    struct shrink_scan_case torn_erase_at_a_program = torn_program_case();
    struct shrink_outcome outcome = {RULE, true};

    zero_cut.cut_operation_index = 0U;
    torn_erase_at_a_program.fault_model = SCAN_FAULT_TORN_ERASE;
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_REPLAY_ERROR,
                          shrink_replay_scan_case(&zero_cut, choices, 7U, &outcome));
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_REPLAY_ERROR,
                          shrink_replay_scan_case(&torn_erase_at_a_program, choices, 7U, &outcome));
}

static void test_replay_refuses_a_null_context_and_a_null_outcome(void)
{
    static const uint32_t choices[7] = {0U, 2U, 0U, 1U, 1U, 0U, 0U};
    struct shrink_scan_case scan_case = torn_program_case();
    struct shrink_outcome outcome = {NULL, false};

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_INVALID_ARGUMENT,
                          shrink_replay_scan_case(NULL, choices, 7U, &outcome));
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_INVALID_ARGUMENT,
                          shrink_replay_scan_case(&scan_case, choices, 7U, NULL));
}

/* The shrinking of the recorded sequence, by the replays listed at the top of this file: draw 1
 * (the 2) stays, draw 3 (a 1) goes, draw 4 (a 1) stays, and the case consumes all 7 draws, so every
 * window leaves too few values and none is kept, and none is trimmed. The replays are the check,
 * the three nonzero draws, the windows of 7 down to 1 values (a window of w values has 8 - w
 * positions: 1 + 2 + 3 + 4 + 5 + 6 + 7 = 28 replays, and the wider windows do not fit), the two
 * nonzero draws again and the failed trim to length 6: 1 + 3 + 28 + 2 + 1 = 35. */
static void test_shrink_of_the_recorded_torn_program_keeps_the_draws_the_violation_needs(void)
{
    static const uint32_t choices[7] = {0U, 2U, 0U, 1U, 1U, 0U, 0U};
    static const uint32_t expected[7] = {0U, 2U, 0U, 0U, 1U, 0U, 0U};
    struct shrink_scan_case scan_case = torn_program_case();
    struct shrink_outcome outcome = {NULL, true};
    uint32_t shortened[7] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(shrink_replay_scan_case, &scan_case, RULE, choices,
                                                 7U, shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(7U, shortened_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, shortened, 7U);
    TEST_ASSERT_EQUAL_UINT64(35U, replay_count);
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK, shrink_replay_scan_case(&scan_case, shortened,
                                                                    shortened_count, &outcome));
    TEST_ASSERT_EQUAL_STRING(RULE, outcome.violation_rule);
    TEST_ASSERT_FALSE(outcome.choices_exhausted);
}

/* Three draws that the case never reads, all 1, follow the recorded ones. Each is zeroed (6 nonzero
 * draws: 1, 3, 4, 7, 8 and 9), which leaves 10 values. The windows of 8 down to 4 values leave
 * fewer than the 7 values that the case consumes, and have 3, 4, 5, 6 and 7 positions. The windows
 * of 3 values leave 7: the first five positions leave another case or lose the 1 at draw 4, and the
 * window at position 5 removes the three unread zeros and is kept, so the sequence has 7 values.
 * The 6 positions of the windows of 2 values and the 7 of 1 value leave fewer than 7 values. The
 * replays are the check, the 6 zeroing replays, the windows 3 + 4 + 5 + 6 + 7 + 6 + 6 + 7 = 44,
 * the two nonzero draws again and the failed trim to length 6: 1 + 6 + 44 + 2 + 1 = 54. */
static void test_shrink_removes_the_trailing_draws_that_the_case_never_reads(void)
{
    static const uint32_t choices[10] = {0U, 2U, 0U, 1U, 1U, 0U, 0U, 1U, 1U, 1U};
    static const uint32_t expected[7] = {0U, 2U, 0U, 0U, 1U, 0U, 0U};
    struct shrink_scan_case scan_case = torn_program_case();
    uint32_t shortened[10] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(shrink_replay_scan_case, &scan_case, RULE, choices,
                                                 10U, shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(7U, shortened_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, shortened, 7U);
    TEST_ASSERT_EQUAL_UINT64(54U, replay_count);
}

/* The value 2 is the first draw of this torn program: the number of completed program units, a pick
 * whose bound is the unit count of the interrupted program, which is 2 for this case. The driver
 * refuses a value that is not below its bound and does not consume it, so the replay stops there
 * with an error status. The refusal is not an outcome of the case: the callback reports no rule,
 * and choices that are not exhausted, with status OK. */
static void test_replay_reports_no_rule_for_a_value_refused_by_its_pick(void)
{
    static const uint32_t choices[7] = {2U, 2U, 0U, 1U, 1U, 0U, 0U};
    struct shrink_scan_case scan_case = torn_program_case();
    struct shrink_outcome outcome = {RULE, true};

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_replay_scan_case(&scan_case, choices, 7U, &outcome));
    TEST_ASSERT_NULL(outcome.violation_rule);
    TEST_ASSERT_FALSE(outcome.choices_exhausted);
}

/* The sequence of the test above is the first replay of a shrink. Its refused value makes that
 * replay fail to reproduce the rule, so the shrink stops at once with NOT_REPRODUCED and shortens
 * nothing. */
static void test_shrink_of_a_sequence_refused_by_its_first_pick_does_not_reproduce_the_rule(void)
{
    static const uint32_t choices[7] = {2U, 2U, 0U, 1U, 1U, 0U, 0U};
    struct shrink_scan_case scan_case = torn_program_case();
    uint32_t shortened[7] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_NOT_REPRODUCED,
                          shrink_choice_sequence(shrink_replay_scan_case, &scan_case, RULE, choices,
                                                 7U, shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(0U, shortened_count);
    TEST_ASSERT_EQUAL_UINT64(1U, replay_count);
}

/* The sequence 0,0,0,1,1,0,0 recovers completely, so it does not reproduce the rule. */
static void test_shrink_refuses_a_sequence_of_the_case_that_does_not_violate_the_rule(void)
{
    static const uint32_t choices[7] = {0U, 0U, 0U, 1U, 1U, 0U, 0U};
    struct shrink_scan_case scan_case = torn_program_case();
    uint32_t shortened[7] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_NOT_REPRODUCED,
                          shrink_choice_sequence(shrink_replay_scan_case, &scan_case, RULE, choices,
                                                 7U, shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(0U, shortened_count);
    TEST_ASSERT_EQUAL_UINT64(1U, replay_count);
}

static void test_shrink_of_a_case_that_cannot_run_returns_the_replay_error(void)
{
    static const uint32_t choices[7] = {0U, 2U, 0U, 1U, 1U, 0U, 0U};
    struct shrink_scan_case scan_case = torn_program_case();
    uint32_t shortened[7] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    scan_case.cut_operation_index = 0U;
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_REPLAY_ERROR,
                          shrink_choice_sequence(shrink_replay_scan_case, &scan_case, RULE, choices,
                                                 7U, shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(0U, shortened_count);
    TEST_ASSERT_EQUAL_UINT64(1U, replay_count);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_replay_reports_the_rule_of_the_recorded_case);
    RUN_TEST(test_replay_reports_no_rule_for_a_case_that_recovers_completely);
    RUN_TEST(test_replay_reports_exhausted_choices_beside_the_rule_of_a_short_sequence);
    RUN_TEST(test_replay_reports_exhausted_choices_when_the_library_rejects_the_update);
    RUN_TEST(test_replay_returns_an_error_for_a_case_that_cannot_run);
    RUN_TEST(test_replay_refuses_a_null_context_and_a_null_outcome);
    RUN_TEST(test_shrink_of_the_recorded_torn_program_keeps_the_draws_the_violation_needs);
    RUN_TEST(test_shrink_removes_the_trailing_draws_that_the_case_never_reads);
    RUN_TEST(test_shrink_refuses_a_sequence_of_the_case_that_does_not_violate_the_rule);
    RUN_TEST(test_shrink_of_a_case_that_cannot_run_returns_the_replay_error);
    RUN_TEST(test_replay_reports_no_rule_for_a_value_refused_by_its_pick);
    RUN_TEST(test_shrink_of_a_sequence_refused_by_its_first_pick_does_not_reproduce_the_rule);
    return UNITY_END();
}
