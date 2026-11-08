/* The prefix driver with an answer bound, which answers every pick of one bound with an answered
 * value and takes every other pick from the prefix in order. Statuses that no test returns, with
 * their reasons: CHOICE_STATUS_NO_MEMORY is not reached, because the allocation failures of this
 * host module are not simulated, and CHOICE_STATUS_COUNTER_OVERFLOW from choice_pick is not
 * reached, because the recorded count would need SIZE_MAX picks. */

#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>

#include "unity.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* A pick of the answer bound 3 answers 2 without consuming the prefix. The picks ask for the bounds
 * 2, 3, 2, 2 and 3 against the prefix {1, 1}: the first bound-2 pick takes 1, the bound-3 pick
 * answers 2, the second bound-2 pick takes the second entry 1, and the last bound-2 pick is past
 * the prefix, so it answers 0. The driver never reports exhaustion. */
static void
test_answer_for_bound_pick_answers_the_answered_value_without_consuming_a_prefix_entry(void)
{
    static const uint32_t prefix[2] = {1U, 1U};
    static const uint32_t asked_bounds[5] = {2U, 3U, 2U, 2U, 3U};
    static const uint32_t expected_values[5] = {1U, 2U, 1U, 0U, 2U};
    struct choice_driver *driver = NULL;
    const uint32_t *recorded = NULL;
    const uint32_t *bounds = NULL;
    size_t recorded_count = 0U;
    size_t bound_count = 0U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_prefix_with_answer_for_bound(prefix, 2U, 3U, 2U, &driver));
    for (size_t index = 0U; index < 5U; ++index) {
        uint32_t value = 0xFFFFFFFFU;
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, asked_bounds[index], &value));
        TEST_ASSERT_EQUAL_UINT32(expected_values[index], value);
    }
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    TEST_ASSERT_FALSE(choice_replay_rejected(driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_get_bounds(driver, &bounds, &bound_count));
    TEST_ASSERT_EQUAL_UINT(5U, recorded_count);
    TEST_ASSERT_EQUAL_UINT(5U, bound_count);
    for (size_t index = 0U; index < 5U; ++index) {
        TEST_ASSERT_EQUAL_UINT32(expected_values[index], recorded[index]);
        TEST_ASSERT_EQUAL_UINT32(asked_bounds[index], bounds[index]);
    }
    choice_driver_destroy(driver);
}

/* The largest answered value of a bound, 3 for the bound 4, answers every pick of that bound, also
 * past the prefix. The prefix here is empty, so the bound-2 pick answers 0 from the empty prefix.
 */
static void test_answer_for_bound_answers_the_largest_value_below_it(void)
{
    struct choice_driver *driver = NULL;
    uint32_t value = 0U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_prefix_with_answer_for_bound(NULL, 0U, 4U, 3U, &driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 4U, &value));
    TEST_ASSERT_EQUAL_UINT32(3U, value);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 2U, &value));
    TEST_ASSERT_EQUAL_UINT32(0U, value);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 4U, &value));
    TEST_ASSERT_EQUAL_UINT32(3U, value);
    choice_driver_destroy(driver);
}

/* The answer bound 1 has the only value 0, which answers every pick of bound 1 without consuming a
 * prefix entry. A prefix entry of 0 still answers the bound-2 pick that follows. */
static void test_answer_for_bound_of_one_answers_zero_and_keeps_the_prefix_for_other_bounds(void)
{
    static const uint32_t prefix[1] = {1U};
    struct choice_driver *driver = NULL;
    uint32_t value = 0xFFFFFFFFU;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_prefix_with_answer_for_bound(prefix, 1U, 1U, 0U, &driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 1U, &value));
    TEST_ASSERT_EQUAL_UINT32(0U, value);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 2U, &value));
    TEST_ASSERT_EQUAL_UINT32(1U, value);
    choice_driver_destroy(driver);
}

/* A prefix entry that is not below the bound of its pick is refused with VALUE_OUT_OF_RANGE and is
 * not consumed. The prefix {2, 1} with the answer bound 3 refuses the bound-2 pick, answers the
 * answer bound-3 pick with 2, and then refuses the same bound-2 pick again. */
static void test_prefix_entry_outside_its_bound_is_refused_and_not_consumed(void)
{
    static const uint32_t prefix[2] = {2U, 1U};
    struct choice_driver *driver = NULL;
    uint32_t value = 0xFFFFFFFFU;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_prefix_with_answer_for_bound(prefix, 2U, 3U, 2U, &driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_VALUE_OUT_OF_RANGE, choice_pick(driver, 2U, &value));
    TEST_ASSERT_TRUE(choice_replay_rejected(driver));
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 3U, &value));
    TEST_ASSERT_EQUAL_UINT32(2U, value);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_VALUE_OUT_OF_RANGE, choice_pick(driver, 2U, &value));
    choice_driver_destroy(driver);
}

/* Creation refuses a NULL output, a zero answer bound, an answered value that is not below the
 * answer bound, and a NULL prefix with a nonzero count, and it clears the output on each refusal.
 */
static void test_answer_for_bound_creation_refuses_invalid_arguments_and_clears_the_output(void)
{
    static const uint32_t prefix[1] = {0U};
    struct choice_driver *valid = NULL;
    struct choice_driver *driver = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_prefix_with_answer_for_bound(prefix, 1U, 3U, 2U, &valid));
    driver = valid;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT,
                          choice_create_prefix_with_answer_for_bound(prefix, 1U, 0U, 0U, &driver));
    TEST_ASSERT_NULL(driver);
    choice_driver_destroy(valid);

    valid = NULL;
    driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_prefix_with_answer_for_bound(prefix, 1U, 3U, 2U, &valid));
    driver = valid;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT,
                          choice_create_prefix_with_answer_for_bound(prefix, 1U, 3U, 3U, &driver));
    TEST_ASSERT_NULL(driver);
    choice_driver_destroy(valid);

    valid = NULL;
    driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_prefix_with_answer_for_bound(prefix, 1U, 3U, 2U, &valid));
    driver = valid;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT,
                          choice_create_prefix_with_answer_for_bound(NULL, 1U, 3U, 2U, &driver));
    TEST_ASSERT_NULL(driver);
    choice_driver_destroy(valid);

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT,
                          choice_create_prefix_with_answer_for_bound(prefix, 1U, 3U, 2U, NULL));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(
        test_answer_for_bound_pick_answers_the_answered_value_without_consuming_a_prefix_entry);
    RUN_TEST(test_answer_for_bound_answers_the_largest_value_below_it);
    RUN_TEST(test_answer_for_bound_of_one_answers_zero_and_keeps_the_prefix_for_other_bounds);
    RUN_TEST(test_prefix_entry_outside_its_bound_is_refused_and_not_consumed);
    RUN_TEST(test_answer_for_bound_creation_refuses_invalid_arguments_and_clears_the_output);
    return UNITY_END();
}
