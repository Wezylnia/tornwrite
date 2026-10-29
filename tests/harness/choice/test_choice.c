/* Statuses that no test returns, with their reasons. CHOICE_STATUS_NO_MEMORY is not reached: the
 * allocation failures of this host module are not simulated. CHOICE_STATUS_COUNTER_OVERFLOW from
 * choice_pick is not reached: the recorded count would need SIZE_MAX picks. */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <choice/choice.h>

#include "inexact_assertions.h"
#include "input_generator.h"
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

static void test_pick_with_bound_one_always_returns_zero(void)
{
    struct choice_driver *driver = NULL;
    uint32_t value = UINT32_MAX;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(UINT64_C(3), &driver));
    for (size_t pick = 0U; pick < 8U; ++pick) {
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 1U, &value));
        TEST_ASSERT_EQUAL_UINT32(0U, value);
    }
    choice_driver_destroy(driver);
}

static void test_replay_accepts_a_value_below_the_largest_bound_and_refuses_the_bound(void)
{
    static const uint32_t values[] = {UINT32_MAX - 1U, UINT32_MAX};
    struct choice_driver *driver = NULL;
    uint32_t value = 0U;
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(values, 2U, &driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, UINT32_MAX, &value));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX - 1U, value);
    value = 42U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_VALUE_OUT_OF_RANGE,
                          choice_pick(driver, UINT32_MAX, &value));
    TEST_ASSERT_EQUAL_UINT32(42U, value);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(1U, recorded_count);
    choice_driver_destroy(driver);
}

static void test_empty_replay_is_exhausted_at_its_first_request(void)
{
    struct choice_driver *driver = NULL;
    uint32_t value = 7U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(NULL, 0U, &driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_EXHAUSTED, choice_pick(driver, 2U, &value));
    TEST_ASSERT_EQUAL_UINT32(7U, value);
    TEST_ASSERT_TRUE(choice_replay_exhausted(driver));
    choice_driver_destroy(driver);
}

static void test_prefix_accepts_a_value_below_its_bound_and_refuses_the_bound(void)
{
    static const uint32_t accepted[] = {2U};
    static const uint32_t refused[] = {3U};
    struct choice_driver *driver = NULL;
    struct choice_driver *refusing = NULL;
    uint32_t value = 0U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(accepted, 1U, &driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 3U, &value));
    TEST_ASSERT_EQUAL_UINT32(2U, value);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(refused, 1U, &refusing));
    value = 42U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_VALUE_OUT_OF_RANGE, choice_pick(refusing, 3U, &value));
    TEST_ASSERT_EQUAL_UINT32(42U, value);
    choice_driver_destroy(refusing);
    choice_driver_destroy(driver);
}

static void test_empty_prefix_returns_zero_for_every_request(void)
{
    struct choice_driver *driver = NULL;
    uint32_t value = 9U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &driver));
    for (size_t pick = 0U; pick < 4U; ++pick) {
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 5U, &value));
        TEST_ASSERT_EQUAL_UINT32(0U, value);
    }
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    choice_driver_destroy(driver);
}

static void test_prefix_rejects_a_sequence_size_overflow_before_copying(void)
{
    const uint32_t single_choice = 0U;
    struct choice_driver *driver = (struct choice_driver *)1;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_COUNTER_OVERFLOW,
                          choice_create_prefix(&single_choice, SIZE_MAX, &driver));
    TEST_ASSERT_NULL(driver);
}

static void test_fresh_random_driver_has_recorded_nothing(void)
{
    struct choice_driver *driver = NULL;
    const uint32_t *values = NULL;
    const uint32_t *bounds = NULL;
    size_t value_count = 9U;
    size_t bound_count = 9U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(UINT64_C(11), &driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_get_recorded(driver, &values, &value_count));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_get_bounds(driver, &bounds, &bound_count));
    TEST_ASSERT_EQUAL_UINT(0U, value_count);
    TEST_ASSERT_EQUAL_UINT(0U, bound_count);
    choice_driver_destroy(driver);
}

/* The unrecorded driver answers the picks of the recorded driver of the same seed, whose literal
 * values the first test pins, and keeps no sequence of values or of bounds. */
static void test_unrecorded_random_driver_gives_the_recorded_values_and_records_nothing(void)
{
    static const uint32_t bounds[] = {2U, 3U, 7U, UINT32_MAX, 1U};
    static const uint32_t expected_choices[] = {1U, 1U, 5U, 1279682540U, 0U};
    uint32_t actual_choices[sizeof(bounds) / sizeof(bounds[0])] = {0U};
    struct choice_driver *driver = NULL;
    const uint32_t *values = NULL;
    const uint32_t *recorded_bounds = NULL;
    size_t value_count = 9U;
    size_t bound_count = 9U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_random_unrecorded(UINT64_C(0x0123456789ABCDEF), &driver));
    for (size_t index = 0U; index < sizeof(bounds) / sizeof(bounds[0]); ++index) {
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                              choice_pick(driver, bounds[index], &actual_choices[index]));
    }
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected_choices, actual_choices,
                                   sizeof(expected_choices) / sizeof(expected_choices[0]));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_get_recorded(driver, &values, &value_count));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_bounds(driver, &recorded_bounds, &bound_count));
    TEST_ASSERT_NULL(values);
    TEST_ASSERT_NULL(recorded_bounds);
    TEST_ASSERT_EQUAL_UINT(0U, value_count);
    TEST_ASSERT_EQUAL_UINT(0U, bound_count);
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    choice_driver_destroy(driver);
}

static void test_unrecorded_random_driver_refuses_invalid_requests(void)
{
    uint32_t value = 91U;
    struct choice_driver *driver = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT,
                          choice_create_random_unrecorded(1U, NULL));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random_unrecorded(1U, &driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT, choice_pick(driver, 0U, &value));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT, choice_pick(driver, 2U, NULL));
    TEST_ASSERT_EQUAL_UINT32(91U, value);
    choice_driver_destroy(driver);
}

static void test_null_arguments_are_refused_and_destroy_accepts_null(void)
{
    struct choice_driver *driver = NULL;
    uint32_t value = 5U;
    const uint32_t *bounds = NULL;
    size_t bound_count = 3U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT, choice_create_prefix(NULL, 0U, NULL));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(UINT64_C(1), &driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT, choice_pick(NULL, 2U, &value));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT, choice_get_bounds(driver, &bounds, NULL));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT,
                          choice_get_bounds(driver, NULL, &bound_count));
    TEST_ASSERT_EQUAL_UINT32(5U, value);
    TEST_ASSERT_FALSE(choice_replay_exhausted(NULL));
    choice_driver_destroy(NULL);
    choice_driver_destroy(driver);
}

#define CHOICE_GENERATED_CASES 64U

/* Returns the bound of case `index` of a generated sequence. The cases rotate through three
 * classes: a bound of one, a small bound from 2 to 16, and a large bound from 2 to UINT32_MAX. */
static uint32_t generated_bound(struct input_generator *generator, size_t index)
{
    switch (index % 3U) {
    case 0U:
        return 1U;
    case 1U:
        return 2U + (uint32_t)input_generator_below(generator, 15U);
    default:
        return 2U + (uint32_t)input_generator_below(generator, UINT32_MAX - 1U);
    }
}

/* Stops the test, naming the seed and the case index of a generated check that failed. */
static void fail_generated_case(uint64_t seed, size_t index)
{
    char message[64];
    (void)snprintf(message, sizeof(message), "seed %llu, case %zu", (unsigned long long)seed,
                   index);
    TEST_FAIL_MESSAGE(message);
}

/* Asserts that a generated sequence reached each class of generated_bound. */
static void expect_each_bound_class(const uint32_t *bounds, size_t count)
{
    size_t ones = 0U;
    size_t small = 0U;
    size_t large = 0U;
    for (size_t index = 0U; index < count; ++index) {
        if (bounds[index] == 1U) {
            ++ones;
        } else if (bounds[index] <= 16U) {
            ++small;
        } else {
            ++large;
        }
    }
    ASSERT_CLASS_REACHED(ones);
    ASSERT_CLASS_REACHED(small);
    ASSERT_CLASS_REACHED(large);
}

static void expect_random_picks_stay_below_their_bounds(uint64_t seed)
{
    struct input_generator generator = {seed};
    struct choice_driver *driver = NULL;
    uint32_t bounds[CHOICE_GENERATED_CASES] = {0U};
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(seed, &driver));
    for (size_t index = 0U; index < CHOICE_GENERATED_CASES; ++index) {
        uint32_t value = UINT32_MAX;
        bounds[index] = generated_bound(&generator, index);
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, bounds[index], &value));
        if (value >= bounds[index]) {
            fail_generated_case(seed, index);
        }
    }
    expect_each_bound_class(bounds, CHOICE_GENERATED_CASES);
    choice_driver_destroy(driver);
}

static void expect_recorded_sequence_replays(uint64_t seed)
{
    struct input_generator generator = {seed};
    struct choice_driver *random_driver = NULL;
    struct choice_driver *replay_driver = NULL;
    struct choice_driver *prefix_driver = NULL;
    uint32_t bounds[CHOICE_GENERATED_CASES] = {0U};
    uint32_t values[CHOICE_GENERATED_CASES] = {0U};
    uint32_t replayed = 0U;
    const uint32_t *recorded_values = NULL;
    const uint32_t *recorded_bounds = NULL;
    size_t value_count = 0U;
    size_t bound_count = 0U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(seed, &random_driver));
    for (size_t index = 0U; index < CHOICE_GENERATED_CASES; ++index) {
        bounds[index] = generated_bound(&generator, index);
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                              choice_pick(random_driver, bounds[index], &values[index]));
    }
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(random_driver, &recorded_values, &value_count));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_bounds(random_driver, &recorded_bounds, &bound_count));
    TEST_ASSERT_EQUAL_UINT32_ARRAY(values, recorded_values, CHOICE_GENERATED_CASES);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(bounds, recorded_bounds, CHOICE_GENERATED_CASES);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(recorded_values, value_count, &replay_driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_prefix(recorded_values, value_count, &prefix_driver));
    for (size_t index = 0U; index < CHOICE_GENERATED_CASES; ++index) {
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                              choice_pick(replay_driver, bounds[index], &replayed));
        if (replayed != values[index]) {
            fail_generated_case(seed, index);
        }
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                              choice_pick(prefix_driver, bounds[index], &replayed));
        if (replayed != values[index]) {
            fail_generated_case(seed, index);
        }
    }
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_EXHAUSTED, choice_pick(replay_driver, 1U, &replayed));
    choice_driver_destroy(prefix_driver);
    choice_driver_destroy(replay_driver);
    choice_driver_destroy(random_driver);
}

/* A replay driver refuses a value that is not below its pick's bound and does not consume it. The
 * refusal is reported by choice_replay_rejected, apart from exhaustion, because the driver was not
 * asked for a value after its last one. A driver whose picks all fit reports no refusal. */
static void test_replay_driver_reports_a_refused_value_apart_from_exhaustion(void)
{
    static const uint32_t refused[1] = {2U};
    static const uint32_t fitting[1] = {1U};
    struct choice_driver *driver = NULL;
    uint32_t value = 0U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(refused, 1U, &driver));
    TEST_ASSERT_FALSE(choice_replay_rejected(driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_VALUE_OUT_OF_RANGE, choice_pick(driver, 2U, &value));
    TEST_ASSERT_TRUE(choice_replay_rejected(driver));
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    choice_driver_destroy(driver);

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(fitting, 1U, &driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 2U, &value));
    TEST_ASSERT_FALSE(choice_replay_rejected(driver));
    choice_driver_destroy(driver);
    TEST_ASSERT_FALSE(choice_replay_rejected(NULL));
}

static void expect_unrecorded_driver_matches_the_recorded_one(uint64_t seed)
{
    struct input_generator generator = {seed};
    struct choice_driver *recorded_driver = NULL;
    struct choice_driver *unrecorded_driver = NULL;
    uint32_t recorded_value = 0U;
    uint32_t unrecorded_value = 0U;
    const uint32_t *values = NULL;
    size_t value_count = 9U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_random(seed, &recorded_driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_random_unrecorded(seed, &unrecorded_driver));
    for (size_t index = 0U; index < CHOICE_GENERATED_CASES; ++index) {
        const uint32_t bound = generated_bound(&generator, index);
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                              choice_pick(recorded_driver, bound, &recorded_value));
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                              choice_pick(unrecorded_driver, bound, &unrecorded_value));
        if (unrecorded_value != recorded_value) {
            fail_generated_case(seed, index);
        }
    }
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(unrecorded_driver, &values, &value_count));
    TEST_ASSERT_EQUAL_UINT(0U, value_count);
    choice_driver_destroy(unrecorded_driver);
    choice_driver_destroy(recorded_driver);
}

static void test_unrecorded_random_driver_matches_the_recorded_one_for_three_seeds(void)
{
    expect_unrecorded_driver_matches_the_recorded_one(UINT64_C(0x20261018));
    expect_unrecorded_driver_matches_the_recorded_one(UINT64_C(0));
    expect_unrecorded_driver_matches_the_recorded_one(UINT64_C(0xFFFFFFFFFFFFFFFF));
}

static void test_random_picks_stay_below_their_bounds_for_three_seeds(void)
{
    expect_random_picks_stay_below_their_bounds(UINT64_C(0x20261018));
    expect_random_picks_stay_below_their_bounds(UINT64_C(0));
    expect_random_picks_stay_below_their_bounds(UINT64_C(0xFFFFFFFFFFFFFFFF));
}

static void test_recorded_sequence_replays_by_replay_and_by_prefix_for_three_seeds(void)
{
    expect_recorded_sequence_replays(UINT64_C(0x20261018));
    expect_recorded_sequence_replays(UINT64_C(0));
    expect_recorded_sequence_replays(UINT64_C(0xFFFFFFFFFFFFFFFF));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_random_choice_sequence_is_seeded_bounded_and_recorded);
    RUN_TEST(test_random_drivers_with_same_seed_and_bounds_match);
    RUN_TEST(test_replay_returns_recorded_values_in_order_and_then_exhausts);
    RUN_TEST(test_out_of_range_replay_value_is_not_consumed);
    RUN_TEST(test_replay_driver_reports_a_refused_value_apart_from_exhaustion);
    RUN_TEST(test_invalid_requests_do_not_record_or_change_outputs);
    RUN_TEST(test_replay_rejects_sequence_size_overflow_before_copying);
    RUN_TEST(test_replay_reports_a_request_past_its_last_value);
    RUN_TEST(test_recorded_bounds_hold_the_bound_of_each_pick);
    RUN_TEST(test_prefix_driver_replays_its_values_then_returns_zero);
    RUN_TEST(test_prefix_driver_refuses_a_prefix_value_outside_its_bound);
    RUN_TEST(test_prefix_and_bounds_refuse_null_arguments);
    RUN_TEST(test_pick_with_bound_one_always_returns_zero);
    RUN_TEST(test_replay_accepts_a_value_below_the_largest_bound_and_refuses_the_bound);
    RUN_TEST(test_empty_replay_is_exhausted_at_its_first_request);
    RUN_TEST(test_prefix_accepts_a_value_below_its_bound_and_refuses_the_bound);
    RUN_TEST(test_empty_prefix_returns_zero_for_every_request);
    RUN_TEST(test_prefix_rejects_a_sequence_size_overflow_before_copying);
    RUN_TEST(test_fresh_random_driver_has_recorded_nothing);
    RUN_TEST(test_unrecorded_random_driver_gives_the_recorded_values_and_records_nothing);
    RUN_TEST(test_unrecorded_random_driver_refuses_invalid_requests);
    RUN_TEST(test_null_arguments_are_refused_and_destroy_accepts_null);
    RUN_TEST(test_unrecorded_random_driver_matches_the_recorded_one_for_three_seeds);
    RUN_TEST(test_random_picks_stay_below_their_bounds_for_three_seeds);
    RUN_TEST(test_recorded_sequence_replays_by_replay_and_by_prefix_for_three_seeds);
    return UNITY_END();
}
