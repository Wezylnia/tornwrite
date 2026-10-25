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

/* The shrinking algorithm is tested against two models of a case, written in this file. The model
 * of `needed_model_replay` consumes a fixed number of choices and reports its rule when a set of
 * positions holds nonzero values. The model of `sum_model_replay` consumes three choices and
 * reports its rule when their sum is at least 4. */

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

/* Hand-derived: the sum model at the sequence 5, 3, 4, 9, 9.
 * - The first replay has the sum 12, so the rule holds.
 * - Zeroing in order: the 5 goes (3 + 4 = 7), the 3 goes (4 is enough), the 4 stays (the sum would
 * be 0), and the two draws that the case never reads go.
 * - Trimming: lengths 4 and 3 still report the rule; length 2 exhausts the case.
 * The result is 0, 0, 4 in 1 + 5 + 3 = 9 replays. A shrinker that zeroed from the last draw would
 * keep the 5 instead. */
static void test_shrink_zeroes_draws_in_order_and_trims_the_unread_tail(void)
{
    static const uint32_t choices[5] = {5U, 3U, 4U, 9U, 9U};
    static const uint32_t expected[3] = {0U, 0U, 4U};
    struct model model = {.rule = MODEL_RULE};
    uint32_t shortened[5] = {0U};
    size_t shortened_count = 99U;
    uint64_t replay_count = 99U;

    TEST_ASSERT_EQUAL_INT(SHRINK_STATUS_OK,
                          shrink_choice_sequence(sum_model_replay, &model, MODEL_RULE, choices, 5U,
                                                 shortened, &shortened_count, &replay_count));
    TEST_ASSERT_EQUAL_UINT(3U, shortened_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, shortened, 3U);
    TEST_ASSERT_EQUAL_UINT64(9U, replay_count);
    TEST_ASSERT_EQUAL_UINT64(9U, model.call_count);
}

/* The same sequence shortened in place gives the same result, and a separate output leaves the
 * input as it was. */
static void test_shrink_in_place_gives_the_same_result_and_a_separate_output_keeps_the_input(void)
{
    static const uint32_t original[5] = {5U, 3U, 4U, 9U, 9U};
    static const uint32_t expected[3] = {0U, 0U, 4U};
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

/* A sequence that is all zeros and a case that needs no choice: no replay for a zero draw, and
 * every trailing draw is removed, so the replays are the first one and one for each of the 3
 * lengths below 3. */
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
    TEST_ASSERT_EQUAL_UINT64(4U, replay_count);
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

/* One draw that the case needs: the first replay, the replay with the draw zeroed and the replay of
 * the empty sequence make 3 replays, which is twice the length plus one. */
static void test_shrink_of_one_needed_draw_makes_twice_the_length_plus_one_replays(void)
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
    TEST_ASSERT_EQUAL_UINT64(3U, replay_count);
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

/* The sum-model case at the sequence 5, 3, 4, 9, 9 makes 9 replays. A replay that cannot run, at
 * each of the 9 and in each phase (the check, the zeroing, the trimming), ends the shrinking with
 * its status, no shortened sequence and a count of the replays made. The 10th replay is never
 * reached, so a failure planned there changes nothing. */
static void test_shrink_stops_at_a_replay_that_cannot_run_for_each_replay_it_makes(void)
{
    static const uint32_t choices[5] = {5U, 3U, 4U, 9U, 9U};
    uint32_t shortened[5] = {0U};

    for (uint64_t failing_call = 1U; failing_call <= 9U; ++failing_call) {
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
    struct model never_reached = {.fail_at_call = 10U, .rule = MODEL_RULE};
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
 * at the consumed count, and the replays must be those of the algorithm: one to check, one for each
 * nonzero draw, and the trimming, which removes the draws above the consumed count and then fails
 * once, unless nothing is consumed. */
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

/* Returns true when the shortened sequence and the replay count are those of the algorithm. */
static bool matches_the_algorithm(const struct generated_case *drawn, const uint32_t *shortened,
                                  size_t shortened_count, uint64_t replay_count)
{
    bool same = shortened_count == drawn->consumed_count;
    for (size_t position = 0U; same && position < drawn->consumed_count; ++position) {
        same = shortened[position] == (drawn->needed[position] ? drawn->choices[position] : 0U);
    }
    const uint64_t trimming = drawn->consumed_count == 0U
                                  ? (uint64_t)drawn->length
                                  : (uint64_t)(drawn->length - drawn->consumed_count) + 1U;
    return same && replay_count == 1U + (uint64_t)drawn->nonzero_count + trimming;
}

/* The classes that the generated cases reached. */
struct generated_classes {
    uint64_t with_a_trimmed_tail;
    uint64_t consuming_nothing;
    uint64_t consuming_choices;
};

/* Draws one case, shortens it, and fails the test, naming the seed and the case index, unless the
 * result and the replays are those of the algorithm and the replays stay within twice the length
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
        !matches_the_algorithm(&drawn, shortened, shortened_count, replay_count) ||
        replay_count != model.call_count || replay_count > 2U * drawn.length + 1U) {
        fail_generated_case(seed, case_index);
    }
    classes->with_a_trimmed_tail += drawn.length > drawn.consumed_count ? 1U : 0U;
    classes->consuming_nothing += drawn.consumed_count == 0U ? 1U : 0U;
    classes->consuming_choices += drawn.consumed_count > 0U ? 1U : 0U;
}

static void test_shrink_of_generated_cases_matches_the_algorithm_on_the_needed_model(void)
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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_shrink_zeroes_draws_in_order_and_trims_the_unread_tail);
    RUN_TEST(test_shrink_in_place_gives_the_same_result_and_a_separate_output_keeps_the_input);
    RUN_TEST(test_shrink_removes_every_draw_of_a_case_that_reads_none);
    RUN_TEST(test_shrink_of_the_empty_sequence_replays_it_once);
    RUN_TEST(test_shrink_of_one_needed_draw_makes_twice_the_length_plus_one_replays);
    RUN_TEST(test_shrink_refuses_a_sequence_whose_first_replay_does_not_report_the_rule);
    RUN_TEST(test_shrink_compares_rules_by_their_text);
    RUN_TEST(test_shrink_stops_at_a_replay_that_cannot_run_for_each_replay_it_makes);
    RUN_TEST(test_shrink_refuses_invalid_arguments_and_reports_no_work);
    RUN_TEST(test_shrink_of_generated_cases_matches_the_algorithm_on_the_needed_model);
    return UNITY_END();
}
