#include <choice/choice.h>

#include "unity.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_random_choice_sequence_is_seeded_bounded_and_recorded(void)
{
    static const uint32_t bounds[] = {2U, 3U, 7U, UINT32_MAX, 1U};
    static const uint32_t expected_choices[] = {1U, 1U, 5U, 1279682540U, 0U};
    uint32_t actual_choices[sizeof(bounds) / sizeof(bounds[0])] = {0U};
    struct choice_driver *driver = NULL;

    const enum choice_status create_status =
        choice_create_random(UINT64_C(0x0123456789ABCDEF), &driver);
    if (create_status != CHOICE_STATUS_OK) {
        choice_driver_destroy(driver);
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, create_status);
        return;
    }

    for (size_t index = 0U; index < sizeof(bounds) / sizeof(bounds[0]); ++index) {
        const enum choice_status next_status =
            choice_pick(driver, bounds[index], &actual_choices[index]);
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, next_status);
    }
    const uint32_t *recorded_choices = NULL;
    size_t recorded_count = 0U;
    const enum choice_status record_status =
        choice_get_recorded(driver, &recorded_choices, &recorded_count);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, record_status);
    TEST_ASSERT_EQUAL_UINT(sizeof(expected_choices) / sizeof(expected_choices[0]), recorded_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected_choices, actual_choices,
                                   sizeof(expected_choices) / sizeof(expected_choices[0]));
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected_choices, recorded_choices, recorded_count);
    choice_driver_destroy(driver);
}

static void test_random_drivers_with_same_seed_and_bounds_match(void)
{
    const uint32_t bounds[] = {4U, 4U, 4U, 4U};
    uint32_t first_choices[4] = {0U};
    uint32_t second_choices[4] = {0U};
    struct choice_driver *first_driver = NULL;
    struct choice_driver *second_driver = NULL;

    const enum choice_status first_create_status = choice_create_random(25U, &first_driver);
    const enum choice_status second_create_status = choice_create_random(25U, &second_driver);
    if (first_create_status != CHOICE_STATUS_OK || second_create_status != CHOICE_STATUS_OK) {
        choice_driver_destroy(first_driver);
        choice_driver_destroy(second_driver);
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, first_create_status);
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, second_create_status);
        return;
    }

    for (size_t index = 0U; index < sizeof(bounds) / sizeof(bounds[0]); ++index) {
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                              choice_pick(first_driver, bounds[index], &first_choices[index]));
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                              choice_pick(second_driver, bounds[index], &second_choices[index]));
    }
    TEST_ASSERT_EQUAL_UINT32_ARRAY(first_choices, second_choices,
                                   sizeof(first_choices) / sizeof(first_choices[0]));
    choice_driver_destroy(first_driver);
    choice_driver_destroy(second_driver);
}

static void test_replay_returns_recorded_values_in_order_and_then_exhausts(void)
{
    uint32_t input_choices[] = {2U, 0U, 3U};
    static const uint32_t expected_choices[] = {2U, 0U, 3U};
    uint32_t actual_choices[3] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
    struct choice_driver *driver = NULL;

    const enum choice_status create_status = choice_create_replay(
        input_choices, sizeof(input_choices) / sizeof(input_choices[0]), &driver);
    if (create_status != CHOICE_STATUS_OK) {
        choice_driver_destroy(driver);
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, create_status);
        return;
    }
    input_choices[0] = UINT32_MAX;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 3U, &actual_choices[0]));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 1U, &actual_choices[1]));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 4U, &actual_choices[2]));
    uint32_t unchanged_choice = 77U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_EXHAUSTED, choice_pick(driver, 4U, &unchanged_choice));

    const uint32_t *recorded_choices = NULL;
    size_t recorded_count = 0U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded_choices, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(3U, recorded_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected_choices, actual_choices, 3U);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected_choices, recorded_choices, 3U);
    TEST_ASSERT_EQUAL_UINT32(77U, unchanged_choice);
    choice_driver_destroy(driver);
}

static void test_out_of_range_replay_value_is_not_consumed(void)
{
    const uint32_t replay_choices[] = {4U};
    uint32_t actual_choice = 55U;
    const uint32_t *recorded_choices = NULL;
    size_t recorded_count = SIZE_MAX;
    struct choice_driver *driver = NULL;

    const enum choice_status create_status = choice_create_replay(replay_choices, 1U, &driver);
    if (create_status != CHOICE_STATUS_OK) {
        choice_driver_destroy(driver);
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, create_status);
        return;
    }

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_VALUE_OUT_OF_RANGE,
                          choice_pick(driver, 4U, &actual_choice));
    TEST_ASSERT_EQUAL_UINT32(55U, actual_choice);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded_choices, &recorded_count));
    TEST_ASSERT_NULL(recorded_choices);
    TEST_ASSERT_EQUAL_UINT(0U, recorded_count);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 5U, &actual_choice));
    TEST_ASSERT_EQUAL_UINT32(4U, actual_choice);
    choice_driver_destroy(driver);
}

static void test_invalid_requests_do_not_record_or_change_outputs(void)
{
    uint32_t choice = 91U;
    const uint32_t *recorded_choices = NULL;
    size_t recorded_count = SIZE_MAX;
    struct choice_driver *driver = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT, choice_create_random(1U, NULL));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT, choice_create_replay(NULL, 1U, &driver));
    TEST_ASSERT_NULL(driver);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(1U, &driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT, choice_pick(driver, 0U, &choice));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT, choice_pick(driver, 2U, NULL));
    TEST_ASSERT_EQUAL_UINT32(91U, choice);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT,
                          choice_get_recorded(driver, NULL, &recorded_count));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded_choices, &recorded_count));
    TEST_ASSERT_NULL(recorded_choices);
    TEST_ASSERT_EQUAL_UINT(0U, recorded_count);
    choice_driver_destroy(driver);
}

static void test_replay_rejects_sequence_size_overflow_before_copying(void)
{
    const uint32_t single_choice = 0U;
    struct choice_driver *driver = (struct choice_driver *)1;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_COUNTER_OVERFLOW,
                          choice_create_replay(&single_choice, SIZE_MAX, &driver));
    TEST_ASSERT_NULL(driver);
}

/* A replay driver reports a request made after its last value. The flag stays clear for requests
 * the sequence served, and a random driver never sets it. */
static void test_replay_reports_a_request_past_its_last_value(void)
{
    static const uint32_t values[] = {1U};
    uint32_t value = 0U;
    struct choice_driver *replay_driver = NULL;
    struct choice_driver *random_driver = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(values, 1U, &replay_driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(7U, &random_driver));
    TEST_ASSERT_FALSE(choice_replay_exhausted(replay_driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(replay_driver, 2U, &value));
    TEST_ASSERT_FALSE(choice_replay_exhausted(replay_driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_EXHAUSTED, choice_pick(replay_driver, 2U, &value));
    TEST_ASSERT_TRUE(choice_replay_exhausted(replay_driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(random_driver, 2U, &value));
    TEST_ASSERT_FALSE(choice_replay_exhausted(random_driver));
    choice_driver_destroy(replay_driver);
    choice_driver_destroy(random_driver);
}

static void test_recorded_bounds_hold_the_bound_of_each_pick(void)
{
    struct choice_driver *driver = NULL;
    uint32_t value = 0U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(UINT64_C(7), &driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 2U, &value));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 3U, &value));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 7U, &value));
    const uint32_t *bounds = NULL;
    size_t bound_count = 0U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_get_bounds(driver, &bounds, &bound_count));
    TEST_ASSERT_EQUAL_UINT(3U, bound_count);
    TEST_ASSERT_EQUAL_UINT32(2U, bounds[0]);
    TEST_ASSERT_EQUAL_UINT32(3U, bounds[1]);
    TEST_ASSERT_EQUAL_UINT32(7U, bounds[2]);
    choice_driver_destroy(driver);
}

static void test_prefix_driver_replays_its_values_then_returns_zero(void)
{
    static const uint32_t prefix[] = {1U, 0U};
    struct choice_driver *driver = NULL;
    uint32_t value = 9U;
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(prefix, 2U, &driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 2U, &value));
    TEST_ASSERT_EQUAL_UINT32(1U, value);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 2U, &value));
    TEST_ASSERT_EQUAL_UINT32(0U, value);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 5U, &value));
    TEST_ASSERT_EQUAL_UINT32(0U, value);
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(3U, recorded_count);
    TEST_ASSERT_EQUAL_UINT32(0U, recorded[2]);
    choice_driver_destroy(driver);
}

static void test_prefix_driver_refuses_a_prefix_value_outside_its_bound(void)
{
    static const uint32_t prefix[] = {4U};
    struct choice_driver *driver = NULL;
    uint32_t value = 9U;
    const uint32_t *recorded = NULL;
    size_t recorded_count = 1U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(prefix, 1U, &driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_VALUE_OUT_OF_RANGE, choice_pick(driver, 3U, &value));
    TEST_ASSERT_EQUAL_UINT32(9U, value);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(0U, recorded_count);
    choice_driver_destroy(driver);
}

static void test_prefix_and_bounds_refuse_null_arguments(void)
{
    struct choice_driver *driver = NULL;
    const uint32_t *bounds = NULL;
    size_t bound_count = 9U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT, choice_create_prefix(NULL, 1U, &driver));
    TEST_ASSERT_NULL(driver);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT,
                          choice_get_bounds(NULL, &bounds, &bound_count));
    TEST_ASSERT_NULL(bounds);
    TEST_ASSERT_EQUAL_UINT(0U, bound_count);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_random_choice_sequence_is_seeded_bounded_and_recorded);
    RUN_TEST(test_random_drivers_with_same_seed_and_bounds_match);
    RUN_TEST(test_replay_returns_recorded_values_in_order_and_then_exhausts);
    RUN_TEST(test_out_of_range_replay_value_is_not_consumed);
    RUN_TEST(test_invalid_requests_do_not_record_or_change_outputs);
    RUN_TEST(test_replay_rejects_sequence_size_overflow_before_copying);
    RUN_TEST(test_replay_reports_a_request_past_its_last_value);
    RUN_TEST(test_recorded_bounds_hold_the_bound_of_each_pick);
    RUN_TEST(test_prefix_driver_replays_its_values_then_returns_zero);
    RUN_TEST(test_prefix_driver_refuses_a_prefix_value_outside_its_bound);
    RUN_TEST(test_prefix_and_bounds_refuse_null_arguments);
    return UNITY_END();
}
