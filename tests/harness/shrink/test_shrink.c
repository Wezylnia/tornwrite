#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <shrink/shrink.h>
#include <unity.h>

#include "inexact_assertions.h"
#include "input_generator.h"

/* The shrinking algorithm is tested against five models of a case, written in this file. The model
 * of `needed_model_replay` consumes a fixed number of choices and reports its rule when a set of
 * positions holds nonzero values. The model of `sum_model_replay` consumes three choices and
 * reports its rule when their sum is at least 4. The model of `gap_model_replay` consumes four
 * choices and reports its rule when two nonzero values lie three positions apart, wherever they
 * are, so that deleting values in front of them keeps the rule. The model of
 * `multiple_model_replay` reports its rule when the first value is nonzero and the length is a
 * multiple of its modulus. The model of `first_or_pair_model_replay` consumes three choices and
 * reports its rule when the first value is nonzero, or when the values at positions 1 and 4 are. */

#define MODEL_RULE "model_rule"

struct model {
    /* Replays made so far; the replay with this number, counted from 1, fails. 0 for none. */
    uint64_t call_count;
    uint64_t fail_at_call;
    /* The needed model: needed[i] is true when position i must hold a nonzero value, for
     * `position_count` positions, and the case consumes `consumed_count` choices. */
    const bool *needed;
    size_t position_count;
    size_t consumed_count;
    /* The rule that the model reports; NULL reports no violation. */
    const char *rule;
    /* The multiple model: the length that the case accepts, a multiple of this number. */
    size_t modulus;
};

void setUp(void)
{
}

void tearDown(void)
{
}

static enum shrink_status needed_model_replay(void *context, const uint32_t *choices,
                                              size_t choice_count,
                                              struct shrink_outcome *outcome_out)
{
    struct model *model = context;
    bool holds = true;

    ++model->call_count;
    if (model->call_count == model->fail_at_call) {
        return SHRINK_STATUS_REPLAY_ERROR;
    }
    for (size_t position = 0U; position < model->position_count; ++position) {
        holds = holds &&
                (!model->needed[position] || (position < choice_count && choices[position] != 0U));
    }
    outcome_out->violation_rule = holds ? model->rule : NULL;
    outcome_out->choices_exhausted = choice_count < model->consumed_count;
    return SHRINK_STATUS_OK;
}

/* The sum of the first three choices, or of fewer when the sequence is shorter. */
static enum shrink_status sum_model_replay(void *context, const uint32_t *choices,
                                           size_t choice_count, struct shrink_outcome *outcome_out)
{
    struct model *model = context;
    uint64_t sum = 0U;

    ++model->call_count;
    if (model->call_count == model->fail_at_call) {
        return SHRINK_STATUS_REPLAY_ERROR;
    }
    for (size_t position = 0U; position < 3U && position < choice_count; ++position) {
        sum += choices[position];
    }
    outcome_out->violation_rule = sum >= 4U ? model->rule : NULL;
    outcome_out->choices_exhausted = choice_count < 3U;
    return SHRINK_STATUS_OK;
}

/* Two nonzero values three positions apart, at any position, and at least four values. */
static enum shrink_status gap_model_replay(void *context, const uint32_t *choices,
                                           size_t choice_count, struct shrink_outcome *outcome_out)
{
    struct model *model = context;
    bool pair = false;

    ++model->call_count;
    if (model->call_count == model->fail_at_call) {
        return SHRINK_STATUS_REPLAY_ERROR;
    }
    for (size_t position = 0U; position + 3U < choice_count; ++position) {
        pair = pair || (choices[position] != 0U && choices[position + 3U] != 0U);
    }
    outcome_out->violation_rule = pair ? model->rule : NULL;
    outcome_out->choices_exhausted = choice_count < 4U;
    return SHRINK_STATUS_OK;
}

/* A nonzero first value, or nonzero values at positions 1 and 4, and at least three values. */
static enum shrink_status first_or_pair_model_replay(void *context, const uint32_t *choices,
                                                     size_t choice_count,
                                                     struct shrink_outcome *outcome_out)
{
    struct model *model = context;

    ++model->call_count;
    if (model->call_count == model->fail_at_call) {
        return SHRINK_STATUS_REPLAY_ERROR;
    }
    const bool first = choice_count > 0U && choices[0] != 0U;
    const bool pair = choice_count > 4U && choices[1] != 0U && choices[4] != 0U;
    outcome_out->violation_rule = first || pair ? model->rule : NULL;
    outcome_out->choices_exhausted = choice_count < 3U;
    return SHRINK_STATUS_OK;
}

/* A nonzero first value and a length that is a nonzero multiple of the model's modulus. */
static enum shrink_status multiple_model_replay(void *context, const uint32_t *choices,
                                                size_t choice_count,
                                                struct shrink_outcome *outcome_out)
{
    struct model *model = context;

    ++model->call_count;
    if (model->call_count == model->fail_at_call) {
        return SHRINK_STATUS_REPLAY_ERROR;
    }
    const bool accepted =
        choice_count > 0U && choice_count % model->modulus == 0U && choices[0] != 0U;
    outcome_out->violation_rule = accepted ? model->rule : NULL;
    outcome_out->choices_exhausted = false;
    return SHRINK_STATUS_OK;
}

/* Hand-derived: the sum model at the sequence 5, 3, 4, 9, 9.
 * - The first replay has the sum 12, so the rule holds.
 * - Zeroing in order: the 5 goes (3 + 4 = 7), the 3 goes (4 is enough), the 4 stays (the sum would
 * be 0), and the two draws that the case never reads go: 5 replays, and the sequence is
 * 0, 0, 4, 0, 0.
 * - Windows, from 8 values down to 1: none of 8, 7 and 6 values fits and none is replayed. Every
 * window of 5, 4 or 3 values leaves fewer than three values, which exhausts the case: 1, 2 and 3
 * replays. Of 2 values, the window at the start leaves 4, 0, 0, which holds and is kept, and the
 * next two windows leave one value: 3 replays. Each of the 3 windows of 1 value leaves two values:
 * 3 replays.
 * - Zeroing again: the 4 stays, 1 replay.
 * - Trimming: length 2 exhausts the case, 1 replay.
 * The result is 4, 0, 0 in 1 + 5 + 12 + 1 + 1 = 20 replays: the window at the start of the zeroed
 * sequence moved the 4 to the front. A shrinker that zeroed from the last draw would keep the 5
 * instead. */
static void test_shrink_zeroes_draws_in_order_removes_windows_and_trims_the_tail(void)
{
    static const uint32_t choices[5] = {5U, 3U, 4U, 9U, 9U};
    static const uint32_t expected[3] = {4U, 0U, 0U};
    struct model model = {.rule = MODEL_RULE};
    uint32_t shortened[5] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(sum_model_replay, &model, MODEL_RULE, choices, 5U,
                                                 shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(3U, shortened_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, shortened, 3U);
    TEST_ASSERT_EQUAL_UINT64(20U, replay_count);
    TEST_ASSERT_EQUAL_UINT64(20U, model.call_count);
}

/* The same sequence shortened in place gives the same result, and a separate output leaves the
 * input as it was. */
static void test_shrink_in_place_gives_the_same_result_and_a_separate_output_keeps_the_input(void)
{
    static const uint32_t original[5] = {5U, 3U, 4U, 9U, 9U};
    static const uint32_t expected[3] = {4U, 0U, 0U};
    uint32_t in_place[5] = {5U, 3U, 4U, 9U, 9U};
    uint32_t input[5] = {5U, 3U, 4U, 9U, 9U};
    uint32_t separate[5] = {0U};
    struct model model = {.rule = MODEL_RULE};
    size_t in_place_count = 0U;
    size_t separate_count = 0U;
    uint64_t replay_count = 0U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(sum_model_replay, &model, MODEL_RULE, in_place, 5U,
                                                 in_place, &in_place_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(3U, in_place_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, in_place, 3U);
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(sum_model_replay, &model, MODEL_RULE, input, 5U,
                                                 separate, &separate_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(3U, separate_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, separate, 3U);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(original, input, 5U);
}

/* A sequence that is all zeros and a case that needs no choice: no replay for a zero draw, and the
 * window of all 3 values holds, so the replays are the first one and that one. */
static void test_shrink_removes_every_draw_of_a_case_that_reads_none(void)
{
    static const uint32_t choices[3] = {0U, 0U, 0U};
    struct model model = {.rule = MODEL_RULE};
    uint32_t shortened[3] = {7U, 7U, 7U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(needed_model_replay, &model, MODEL_RULE, choices,
                                                 3U, shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(0U, shortened_count);
    TEST_ASSERT_EQUAL_UINT64(2U, replay_count);
}

/* The empty sequence is replayed once, to check it, and stays empty. */
static void test_shrink_of_the_empty_sequence_replays_it_once(void)
{
    struct model model = {.rule = MODEL_RULE};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(needed_model_replay, &model, MODEL_RULE, NULL, 0U,
                                                 NULL, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(0U, shortened_count);
    TEST_ASSERT_EQUAL_UINT64(1U, replay_count);
}

/* One draw that the case needs: the first replay, the replay with the draw zeroed, the replay of
 * the empty sequence as the window of 1 value, the replay with the draw zeroed again and the replay
 * of the empty sequence as the trimmed tail make 5 replays. */
static void test_shrink_of_one_needed_draw_replays_it_once_in_each_step(void)
{
    static const uint32_t choices[1] = {7U};
    static const bool needed[1] = {true};
    struct model model = {
        .needed = needed, .position_count = 1U, .consumed_count = 1U, .rule = MODEL_RULE};
    uint32_t shortened[1] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(needed_model_replay, &model, MODEL_RULE, choices,
                                                 1U, shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(1U, shortened_count);
    TEST_ASSERT_EQUAL_UINT32(7U, shortened[0]);
    TEST_ASSERT_EQUAL_UINT64(5U, replay_count);
}

/* A replay that reports another rule, no rule, or its rule with exhausted choices is not the case
 * that the sequence records. Each is refused after one replay, with no shortened sequence. */
static void test_shrink_refuses_a_sequence_whose_first_replay_does_not_report_the_rule(void)
{
    static const uint32_t choices[2] = {1U, 1U};
    static const bool needed[2] = {true, true};
    struct model other_rule = {
        .needed = needed, .position_count = 2U, .consumed_count = 2U, .rule = "other_rule"};
    struct model no_violation = {
        .needed = needed, .position_count = 2U, .consumed_count = 2U, .rule = NULL};
    struct model exhausted = {
        .needed = needed, .position_count = 2U, .consumed_count = 3U, .rule = MODEL_RULE};
    uint32_t shortened[2] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_NOT_REPRODUCED,
                          shrink_choice_sequence(needed_model_replay, &other_rule, MODEL_RULE,
                                                 choices, 2U, shortened, &shortened_count,
                                                 &replay_count));
    TEST_ASSERT_EQUAL_UINT(0U, shortened_count);
    TEST_ASSERT_EQUAL_UINT64(1U, replay_count);
    shortened_count = 99U;
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_NOT_REPRODUCED,
                          shrink_choice_sequence(needed_model_replay, &no_violation, MODEL_RULE,
                                                 choices, 2U, shortened, &shortened_count,
                                                 &replay_count));
    TEST_ASSERT_EQUAL_UINT(0U, shortened_count);
    TEST_ASSERT_EQUAL_UINT64(1U, replay_count);
    shortened_count = 99U;
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_NOT_REPRODUCED,
                          shrink_choice_sequence(needed_model_replay, &exhausted, MODEL_RULE,
                                                 choices, 2U, shortened, &shortened_count,
                                                 &replay_count));
    TEST_ASSERT_EQUAL_UINT(0U, shortened_count);
    TEST_ASSERT_EQUAL_UINT64(1U, replay_count);
}

/* A rule is the same only when its text is the same: a copy at another address is the same rule,
 * and a rule that begins with the same text is not. */
static void test_shrink_compares_rules_by_their_text(void)
{
    static const uint32_t choices[1] = {1U};
    static const bool needed[1] = {true};
    char copy[sizeof(MODEL_RULE)];
    struct model model = {
        .needed = needed, .position_count = 1U, .consumed_count = 1U, .rule = MODEL_RULE};
    struct model longer = {
        .needed = needed, .position_count = 1U, .consumed_count = 1U, .rule = MODEL_RULE "_2"};
    uint32_t shortened[1] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    memcpy(copy, MODEL_RULE, sizeof(copy));
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(needed_model_replay, &model, copy, choices, 1U,
                                                 shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_NOT_REPRODUCED,
                          shrink_choice_sequence(needed_model_replay, &longer, MODEL_RULE, choices,
                                                 1U, shortened, &shortened_count, &replay_count));
}

/* Hand-derived: the gap model at 9, 0, 0, 0, 0, 7, 0, 0, 7, 0, whose rule holds while two nonzero
 * values lie three positions apart and at least four values remain. Zeroing and trimming alone end
 * at 0, 0, 0, 0, 0, 7, 0, 0, 7, because trimming removes values only at the end.
 * - The first replay holds.
 * - Zeroing: the 9 goes (the two 7s are a pair), and each 7 stays: 3 replays.
 * - Windows, from 8 values down to 1. Of 8 values, 3 windows, 7 values 4 windows and 6 values 5
 * windows, and none holds. Of 5 values the window at the start leaves 7, 0, 0, 7, 0, which holds
 * and is kept, and the window at the start of that leaves nothing: 2 replays. Of 4 values, 2
 * replays and none holds; of 3 values, 3; of 2 values, 4. Of 1 value, the windows at the start and
 * the middle leave no pair and the window at the end leaves 7, 0, 0, 7, which holds: 5 replays.
 * That is 3 + 4 + 5 + 2 + 2 + 3 + 4 + 5 = 28 replays.
 * - Zeroing again: each 7 stays, 2 replays. Trimming: length 3 exhausts the case, 1 replay.
 * The result is 7, 0, 0, 7 in 1 + 3 + 28 + 2 + 1 = 35 replays. */
static void test_shrink_removes_the_values_in_front_of_a_pair_that_zeroing_leaves(void)
{
    static const uint32_t choices[10] = {9U, 0U, 0U, 0U, 0U, 7U, 0U, 0U, 7U, 0U};
    static const uint32_t expected[4] = {7U, 0U, 0U, 7U};
    struct model model = {.rule = MODEL_RULE};
    uint32_t shortened[10] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(gap_model_replay, &model, MODEL_RULE, choices, 10U,
                                                 shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(4U, shortened_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, shortened, 4U);
    TEST_ASSERT_EQUAL_UINT64(35U, replay_count);
    TEST_ASSERT_EQUAL_UINT64(35U, model.call_count);
}

/* Hand-derived: the first-or-pair model at 1, 1, 0, 0, 1, 0. The first replay holds (the first
 * value).
 * - Zeroing: the first 1 goes (positions 1 and 4 are a pair), and the other two 1s stay: 3 replays,
 * and the sequence is 0, 1, 0, 0, 1, 0.
 * - Windows. Of 6 values, 1 replay; of 5 values, 2; of 4 values, 3; none holds, since each leaves
 * fewer than three values or no first value and no pair. Of 3 values, 4 positions, and of 2 values,
 * 5, and none holds. Of 1 value, the window at the start leaves 1, 0, 0, 1, 0, which holds, because
 * the 1 is now the first value; the next window at the start leaves a zero first value; the window
 * at position 1 leaves 1, 0, 1, 0, which holds, and the one after it leaves 1, 1, 0, which holds;
 * the windows at position 1 and 2 of that leave two values. That is 6 replays, and the sequence is
 * 1, 1, 0. The windows make 1 + 2 + 3 + 4 + 5 + 6 = 21 replays.
 * - Zeroing again: the first 1 stays (the second is no pair without position 4), and the second 1
 * goes, since the first value now holds the rule alone: 2 replays. The sequence is 1, 0, 0.
 * - Trimming: length 2 exhausts the case, 1 replay.
 * The result is 1, 0, 0 in 1 + 3 + 21 + 2 + 1 = 28 replays. Without the second zeroing it would be
 * 1, 1, 0. */
static void test_shrink_zeroes_again_a_draw_that_the_windows_made_unneeded(void)
{
    static const uint32_t choices[6] = {1U, 1U, 0U, 0U, 1U, 0U};
    static const uint32_t expected[3] = {1U, 0U, 0U};
    struct model model = {.rule = MODEL_RULE};
    uint32_t shortened[6] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(first_or_pair_model_replay, &model, MODEL_RULE,
                                                 choices, 6U, shortened, &shortened_count,
                                                 &replay_count));
    TEST_ASSERT_EQUAL_UINT(3U, shortened_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, shortened, 3U);
    TEST_ASSERT_EQUAL_UINT64(28U, replay_count);
}

/* Hand-derived: the multiple model with the modulus 8 at a 5 and 15 zeros, 16 values. The rule
 * holds at 16 values and at 8, and a window must remove 8 values to keep a multiple of 8.
 * - The first replay holds. Zeroing: the 5 stays, 1 replay.
 * - Of 8 values, the window at the start leaves 8 zeros, which is not accepted, and the window at
 * position 1 leaves 5 and 7 zeros, which holds and is kept: 2 replays.
 * - Of 7 values down to 1, each window leaves a length that is not 8. The 8 values have 9 - w
 * windows of w values: 2, 3, 4, 5, 6, 7 and 8 replays.
 * - Zeroing again: 1 replay. Trimming: length 7 is not accepted, 1 replay.
 * The result is 5 and 7 zeros in 1 + 1 + 2 + 35 + 1 + 1 = 41 replays. */
static void test_shrink_removes_a_window_of_eight_values(void)
{
    static const uint32_t choices[16] = {5U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
                                         0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    static const uint32_t expected[8] = {5U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    struct model model = {.rule = MODEL_RULE, .modulus = 8U};
    uint32_t shortened[16] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(multiple_model_replay, &model, MODEL_RULE, choices,
                                                 16U, shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(8U, shortened_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, shortened, 8U);
    TEST_ASSERT_EQUAL_UINT64(41U, replay_count);
}

/* Hand-derived: the multiple model with the modulus 9 at a 5 and 17 zeros, 18 values. A window of
 * 9 values would leave an accepted length, and no window of more than 8 values is tried.
 * - The first replay holds. Zeroing: 1 replay.
 * - Each of the widths 8 down to 1 leaves a length that is not 9, and has 19 - w windows: 11, 12,
 * 13, 14, 15, 16, 17 and 18 replays, 116 in all.
 * - Zeroing again: 1 replay. Trimming: 17 values are not accepted, 1 replay.
 * The sequence stays 18 values in 1 + 1 + 116 + 1 + 1 = 120 replays, which is below 11 * 18 + 1. */
static void test_shrink_does_not_try_a_window_of_nine_values(void)
{
    static const uint32_t choices[18] = {5U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
                                         0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    struct model model = {.rule = MODEL_RULE, .modulus = 9U};
    uint32_t shortened[18] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(multiple_model_replay, &model, MODEL_RULE, choices,
                                                 18U, shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(18U, shortened_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(choices, shortened, 18U);
    TEST_ASSERT_EQUAL_UINT64(120U, replay_count);
}

/* Hand-derived: a case that needs the first value nonzero and consumes 3 values, at 7, 0, 0, 0, 0.
 * A window that leaves fewer than 3 values exhausts the case and is not kept, even when the rule
 * holds.
 * - The first replay holds. Zeroing: the 7 stays, 1 replay.
 * - Windows. Of 5 values, 1 replay (nothing is left, and the rule needs the 7). Of 4 values, 2
 * replays: the window at the start leaves a zero first value, the window at position 1 leaves one
 * value, which exhausts the case. Of 3 values, 3 replays, each leaving two values. Of 2 values,
 * the window at the start leaves a zero first value, the window at position 1 leaves 7, 0, 0 and is
 * kept, and the window that follows leaves one value: 3 replays. Of 1 value, 3 replays, each
 * leaving two values. 1 + 2 + 3 + 3 + 3 = 12 replays.
 * - Zeroing again: 1 replay. Trimming: length 2 exhausts the case, 1 replay.
 * The result is 7, 0, 0 in 1 + 1 + 12 + 1 + 1 = 16 replays. */
static void test_shrink_keeps_no_window_that_leaves_too_few_values(void)
{
    static const uint32_t choices[5] = {7U, 0U, 0U, 0U, 0U};
    static const uint32_t expected[3] = {7U, 0U, 0U};
    static const bool needed[1] = {true};
    struct model model = {
        .needed = needed, .position_count = 1U, .consumed_count = 3U, .rule = MODEL_RULE};
    uint32_t shortened[5] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(needed_model_replay, &model, MODEL_RULE, choices,
                                                 5U, shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(3U, shortened_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, shortened, 3U);
    TEST_ASSERT_EQUAL_UINT64(16U, replay_count);
}

/* The sum-model case at the sequence 5, 3, 4, 9, 9 makes 20 replays. A replay that cannot run, at
 * each of the 20 and in each phase (the check, the zeroing, the windows, the second zeroing, the
 * trimming), ends the shrinking with its status, no shortened sequence and a count of the replays
 * made. The 21st replay is never reached, so a failure planned there changes nothing. */
static void test_shrink_stops_at_a_replay_that_cannot_run_for_each_replay_it_makes(void)
{
    static const uint32_t choices[5] = {5U, 3U, 4U, 9U, 9U};
    uint32_t shortened[5] = {0U};

    for (uint64_t failing_call = 1U; failing_call <= 20U; ++failing_call) {
        struct model model = {.fail_at_call = failing_call, .rule = MODEL_RULE};
        size_t shortened_count = 99U;
        uint64_t replay_count = 99U;
        TEST_ASSERT_EQUAL_INT_MESSAGE(SHRINK_STATUS_REPLAY_ERROR,
                                      shrink_choice_sequence(sum_model_replay, &model, MODEL_RULE,
                                                             choices, 5U, shortened,
                                                             &shortened_count, &replay_count),
                                      "a replay that cannot run");
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(failing_call, replay_count, "replays made");
        TEST_ASSERT_EQUAL_UINT_MESSAGE(0U, shortened_count, "length after a failure");
    }
    struct model never_reached = {.fail_at_call = 21U, .rule = MODEL_RULE};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(sum_model_replay, &never_reached, MODEL_RULE,
                                                 choices, 5U, shortened, &shortened_count,
                                                 &replay_count));
    TEST_ASSERT_EQUAL_UINT(3U, shortened_count);
}

static void test_shrink_refuses_invalid_arguments_and_reports_no_work(void)
{
    static const uint32_t choices[2] = {1U, 1U};
    struct model model = {.rule = MODEL_RULE};
    uint32_t shortened[2] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_INVALID_ARGUMENT,
                          shrink_choice_sequence(NULL, &model, MODEL_RULE, choices, 2U, shortened,
                                                 &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(0U, shortened_count);
    TEST_ASSERT_EQUAL_UINT64(0U, replay_count);
    shortened_count = 99U;
    replay_count = 99U;
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_INVALID_ARGUMENT,
                          shrink_choice_sequence(needed_model_replay, &model, NULL, choices, 2U,
                                                 shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(0U, shortened_count);
    TEST_ASSERT_EQUAL_UINT64(0U, replay_count);
    shortened_count = 99U;
    replay_count = 99U;
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_INVALID_ARGUMENT,
                          shrink_choice_sequence(needed_model_replay, &model, MODEL_RULE, NULL, 2U,
                                                 shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(0U, shortened_count);
    shortened_count = 99U;
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_INVALID_ARGUMENT,
                          shrink_choice_sequence(needed_model_replay, &model, MODEL_RULE, choices,
                                                 2U, NULL, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(0U, shortened_count);
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_INVALID_ARGUMENT,
                          shrink_choice_sequence(needed_model_replay, &model, MODEL_RULE, choices,
                                                 2U, shortened, NULL, &replay_count));
    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_INVALID_ARGUMENT,
                          shrink_choice_sequence(needed_model_replay, &model, MODEL_RULE, choices,
                                                 2U, shortened, &shortened_count, NULL));
    TEST_ASSERT_EQUAL_UINT64(0U, model.call_count);
}

/* Generated cases of the needed model. A case draws a length of 0 to 12, the positions that it
 * needs (each with one chance in three), a consumed count from the highest needed position plus one
 * to the length, and a sequence that is nonzero at every needed position and a random value, often
 * zero, elsewhere. The shortened sequence must keep each needed value, hold zero elsewhere and end
 * at the consumed count: a window that holds can only lie after the last needed position, because
 * deleting values in front of a needed one moves a zero onto it. The replays must be the calls
 * that the model counted, and at most 11 times the length plus one, which is 1 and the 8 widths of
 * windows and the three other steps, each of at most the length. */
#define GENERATED_SEED_COUNT 3U
#define GENERATED_CASES      200U
#define GENERATED_MAX_LENGTH 12U

static const uint64_t generated_seeds[GENERATED_SEED_COUNT] = {UINT64_C(0x20261024), UINT64_C(7),
                                                               UINT64_C(0xFFFFFFFFFFFFFFFF)};

struct generated_case {
    uint32_t choices[GENERATED_MAX_LENGTH];
    bool needed[GENERATED_MAX_LENGTH];
    size_t length;
    size_t consumed_count;
    size_t nonzero_count;
};

/* Draws a nonzero value that is 1, the largest 32-bit value or a random one. */
static uint32_t draw_nonzero(struct input_generator *generator)
{
    const uint64_t kind = input_generator_below(generator, 3U);
    if (kind == 0U) {
        return 1U;
    }
    if (kind == 1U) {
        return UINT32_MAX;
    }
    return 1U + (uint32_t)input_generator_below(generator, UINT32_MAX);
}

static struct generated_case draw_case(struct input_generator *generator)
{
    struct generated_case drawn = {{0U}, {false}, 0U, 0U, 0U};
    size_t highest_needed_plus_one = 0U;

    drawn.length = (size_t)input_generator_below(generator, GENERATED_MAX_LENGTH + 1U);
    for (size_t position = 0U; position < drawn.length; ++position) {
        drawn.needed[position] = input_generator_below(generator, 3U) == 0U;
        if (drawn.needed[position]) {
            drawn.choices[position] = draw_nonzero(generator);
            highest_needed_plus_one = position + 1U;
        } else if (input_generator_below(generator, 2U) == 0U) {
            drawn.choices[position] = draw_nonzero(generator);
        }
        drawn.nonzero_count += drawn.choices[position] != 0U ? 1U : 0U;
    }
    drawn.consumed_count =
        highest_needed_plus_one +
        (size_t)input_generator_below(generator, drawn.length - highest_needed_plus_one + 1U);
    return drawn;
}

static void fail_generated_case(uint64_t seed, size_t case_index)
{
    char message[64];
    (void)snprintf(message, sizeof(message), "seed 0x%" PRIX64 " case %zu", seed, case_index);
    TEST_FAIL_MESSAGE(message);
}

/* Returns true when the shortened sequence keeps each needed value, holds zero elsewhere and ends
 * at the consumed count. */
static bool keeps_the_needed_values(const struct generated_case *drawn, const uint32_t *shortened,
                                    size_t shortened_count)
{
    bool same = shortened_count == drawn->consumed_count;
    for (size_t position = 0U; same && position < drawn->consumed_count; ++position) {
        same = shortened[position] == (drawn->needed[position] ? drawn->choices[position] : 0U);
    }
    return same;
}

/* The classes that the generated cases reached. */
struct generated_classes {
    uint64_t with_a_trimmed_tail;
    uint64_t consuming_nothing;
    uint64_t consuming_choices;
};

/* Draws one case, shortens it, and fails the test, naming the seed and the case index, unless the
 * result keeps the needed values and the replays are the model's calls, at most 11 times the length
 * plus one. */
static void run_generated_case(uint64_t seed, size_t case_index, struct input_generator *generator,
                               struct generated_classes *classes)
{
    const struct generated_case drawn = draw_case(generator);
    struct model model = {.needed = drawn.needed,
                          .position_count = drawn.length,
                          .consumed_count = drawn.consumed_count,
                          .rule = MODEL_RULE};
    uint32_t shortened[GENERATED_MAX_LENGTH] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;
    const enum shrink_status status =
        shrink_choice_sequence(needed_model_replay, &model, MODEL_RULE, drawn.choices, drawn.length,
                               shortened, &shortened_count, &replay_count);

    if (status != SHRINK_STATUS_OK ||
        !keeps_the_needed_values(&drawn, shortened, shortened_count) ||
        replay_count != model.call_count || replay_count > 11U * drawn.length + 1U) {
        fail_generated_case(seed, case_index);
    }
    classes->with_a_trimmed_tail += drawn.length > drawn.consumed_count ? 1U : 0U;
    classes->consuming_nothing += drawn.consumed_count == 0U ? 1U : 0U;
    classes->consuming_choices += drawn.consumed_count > 0U ? 1U : 0U;
}

static void test_shrink_of_generated_cases_keeps_the_needed_values_on_the_needed_model(void)
{
    struct generated_classes classes = {0U, 0U, 0U};
    for (size_t seed_index = 0U; seed_index < GENERATED_SEED_COUNT; ++seed_index) {
        struct input_generator generator = {generated_seeds[seed_index]};
        for (size_t case_index = 0U; case_index < GENERATED_CASES; ++case_index) {
            run_generated_case(generated_seeds[seed_index], case_index, &generator, &classes);
        }
    }
    ASSERT_CLASS_REACHED(classes.with_a_trimmed_tail);
    ASSERT_CLASS_REACHED(classes.consuming_nothing);
    ASSERT_CLASS_REACHED(classes.consuming_choices);
}

/* Generated cases of the gap model. A case draws a length of 4 to 24 and a position for a pair,
 * puts a nonzero value there and three positions after it, and draws every other position nonzero
 * with one chance in three. Zeroing leaves one pair: the rule needs two values, and each value that
 * is not in the last pair of the sequence goes first. The windows and the trimming then remove
 * every value in front of the pair and after it, so the shortened sequence is a nonzero value, two
 * zeros and a nonzero value, and the replays are the model's calls, at most 11 times the length
 * plus one. */
#define GAP_MAX_LENGTH 24U

/* The classes that the generated gap cases reached. */
struct gap_classes {
    uint64_t values_before_the_pair;
    uint64_t values_after_the_pair;
    uint64_t pair_at_the_start_and_end;
};

static void run_generated_gap_case(uint64_t seed, size_t case_index,
                                   struct input_generator *generator, struct gap_classes *classes)
{
    uint32_t choices[GAP_MAX_LENGTH] = {0U};
    uint32_t shortened[GAP_MAX_LENGTH] = {0U};
    const size_t length = 4U + (size_t)input_generator_below(generator, GAP_MAX_LENGTH - 3U);
    const size_t pair = (size_t)input_generator_below(generator, length - 3U);
    struct model model = {.rule = MODEL_RULE};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    for (size_t position = 0U; position < length; ++position) {
        choices[position] =
            input_generator_below(generator, 3U) == 0U ? draw_nonzero(generator) : 0U;
    }
    choices[pair] = draw_nonzero(generator);
    choices[pair + 3U] = draw_nonzero(generator);
    const enum shrink_status status =
        shrink_choice_sequence(gap_model_replay, &model, MODEL_RULE, choices, length, shortened,
                               &shortened_count, &replay_count);

    if (status != SHRINK_STATUS_OK || shortened_count != 4U || shortened[0] == 0U ||
        shortened[1] != 0U || shortened[2] != 0U || shortened[3] == 0U ||
        replay_count != model.call_count || replay_count > 11U * length + 1U) {
        fail_generated_case(seed, case_index);
    }
    classes->values_before_the_pair += pair > 0U ? 1U : 0U;
    classes->values_after_the_pair += pair + 4U < length ? 1U : 0U;
    classes->pair_at_the_start_and_end += pair == 0U && length == 4U ? 1U : 0U;
}

static void test_shrink_of_generated_cases_leaves_one_pair_on_the_gap_model(void)
{
    struct gap_classes classes = {0U, 0U, 0U};
    for (size_t seed_index = 0U; seed_index < GENERATED_SEED_COUNT; ++seed_index) {
        struct input_generator generator = {generated_seeds[seed_index]};
        for (size_t case_index = 0U; case_index < GENERATED_CASES; ++case_index) {
            run_generated_gap_case(generated_seeds[seed_index], case_index, &generator, &classes);
        }
    }
    ASSERT_CLASS_REACHED(classes.values_before_the_pair);
    ASSERT_CLASS_REACHED(classes.values_after_the_pair);
    ASSERT_CLASS_REACHED(classes.pair_at_the_start_and_end);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_shrink_zeroes_draws_in_order_removes_windows_and_trims_the_tail);
    RUN_TEST(test_shrink_in_place_gives_the_same_result_and_a_separate_output_keeps_the_input);
    RUN_TEST(test_shrink_removes_every_draw_of_a_case_that_reads_none);
    RUN_TEST(test_shrink_of_the_empty_sequence_replays_it_once);
    RUN_TEST(test_shrink_of_one_needed_draw_replays_it_once_in_each_step);
    RUN_TEST(test_shrink_refuses_a_sequence_whose_first_replay_does_not_report_the_rule);
    RUN_TEST(test_shrink_compares_rules_by_their_text);
    RUN_TEST(test_shrink_removes_the_values_in_front_of_a_pair_that_zeroing_leaves);
    RUN_TEST(test_shrink_zeroes_again_a_draw_that_the_windows_made_unneeded);
    RUN_TEST(test_shrink_removes_a_window_of_eight_values);
    RUN_TEST(test_shrink_does_not_try_a_window_of_nine_values);
    RUN_TEST(test_shrink_keeps_no_window_that_leaves_too_few_values);
    RUN_TEST(test_shrink_stops_at_a_replay_that_cannot_run_for_each_replay_it_makes);
    RUN_TEST(test_shrink_refuses_invalid_arguments_and_reports_no_work);
    RUN_TEST(test_shrink_of_generated_cases_keeps_the_needed_values_on_the_needed_model);
    RUN_TEST(test_shrink_of_generated_cases_leaves_one_pair_on_the_gap_model);
    return UNITY_END();
}
