/* The bound-table driver of the choice module, which answers a pick by its bound. Statuses that no
 * test returns, with their reasons: CHOICE_STATUS_NO_MEMORY is not reached, because the allocation
 * failures of this host module are not simulated, and CHOICE_STATUS_COUNTER_OVERFLOW from
 * choice_pick is not reached, because the recorded count would need SIZE_MAX picks. */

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

/* Creates a driver for `table`, which holds `count` entries. */
static struct choice_driver *create_by_bound(const uint32_t *table, size_t count)
{
    struct choice_driver *driver = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_by_bound(table, count, &driver));
    return driver;
}

/* The entry i of a table answers every pick with the bound i + 1. The picks ask for the bounds
 * 3, 2, 3, 1, 4 and 3, so a bound is asked more than once and an entry is not consumed, and the
 * answers are the entries 2, 1, 2, 0, 0 and 2. The table is changed after the driver is created,
 * which a driver that kept the pointer would answer with 0 for the third bound. */
static void test_by_bound_driver_answers_each_pick_by_its_bound_and_keeps_its_own_copy(void)
{
    uint32_t table[4] = {0U, 1U, 2U, 0U};
    static const uint32_t asked_bounds[6] = {3U, 2U, 3U, 1U, 4U, 3U};
    static const uint32_t expected_values[6] = {2U, 1U, 2U, 0U, 0U, 2U};
    struct choice_driver *driver = create_by_bound(table, 4U);
    const uint32_t *recorded_values = NULL;
    const uint32_t *recorded_bounds = NULL;
    size_t value_count = 0U;
    size_t bound_count = 0U;

    table[2] = 0U;
    for (size_t index = 0U; index < 6U; ++index) {
        uint32_t value = UINT32_MAX;

        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, asked_bounds[index], &value));
        TEST_ASSERT_EQUAL_UINT32(expected_values[index], value);
    }
    /* The caller's table holds the changed entry, so the answers above came from the driver's
     * copy. */
    TEST_ASSERT_EQUAL_UINT32(0U, table[2]);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded_values, &value_count));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_bounds(driver, &recorded_bounds, &bound_count));
    TEST_ASSERT_EQUAL_UINT(6U, value_count);
    TEST_ASSERT_EQUAL_UINT(6U, bound_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected_values, recorded_values, 6U);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(asked_bounds, recorded_bounds, 6U);
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    choice_driver_destroy(driver);
}

/* The table has three entries. The bound 3 is the largest that it answers, and the bound 4 and the
 * largest bound lie past it: each is refused with EXHAUSTED, leaves the output and the recorded
 * picks as they were, and marks the driver, which answers the bound 2 afterwards. */
static void test_by_bound_driver_refuses_a_bound_past_its_table_and_marks_itself_exhausted(void)
{
    static const uint32_t table[3] = {0U, 1U, 2U};
    struct choice_driver *driver = create_by_bound(table, 3U);
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;
    uint32_t value = 77U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 3U, &value));
    TEST_ASSERT_EQUAL_UINT32(2U, value);
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    value = 77U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_EXHAUSTED, choice_pick(driver, 4U, &value));
    TEST_ASSERT_EQUAL_UINT32(77U, value);
    TEST_ASSERT_TRUE(choice_replay_exhausted(driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_EXHAUSTED, choice_pick(driver, UINT32_MAX, &value));
    TEST_ASSERT_EQUAL_UINT32(77U, value);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(1U, recorded_count);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 2U, &value));
    TEST_ASSERT_EQUAL_UINT32(1U, value);
    choice_driver_destroy(driver);
}

/* The entry of the bound 2 is 2, which is not below that bound. The pick is refused with
 * VALUE_OUT_OF_RANGE, leaves the output and the recorded picks as they were, and does not mark the
 * driver; the bound 3, whose entry 2 is below it, is answered. */
static void test_by_bound_driver_refuses_an_entry_that_is_not_below_its_bound(void)
{
    static const uint32_t table[3] = {0U, 2U, 2U};
    struct choice_driver *driver = create_by_bound(table, 3U);
    const uint32_t *recorded = NULL;
    size_t recorded_count = SIZE_MAX;
    uint32_t value = 55U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_VALUE_OUT_OF_RANGE, choice_pick(driver, 2U, &value));
    TEST_ASSERT_EQUAL_UINT32(55U, value);
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded, &recorded_count));
    TEST_ASSERT_NULL(recorded);
    TEST_ASSERT_EQUAL_UINT(0U, recorded_count);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 3U, &value));
    TEST_ASSERT_EQUAL_UINT32(2U, value);
    choice_driver_destroy(driver);
}

static void test_by_bound_driver_with_an_empty_table_refuses_its_first_pick(void)
{
    struct choice_driver *driver = create_by_bound(NULL, 0U);
    uint32_t value = 7U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_EXHAUSTED, choice_pick(driver, 1U, &value));
    TEST_ASSERT_EQUAL_UINT32(7U, value);
    TEST_ASSERT_TRUE(choice_replay_exhausted(driver));
    choice_driver_destroy(driver);
}

static void test_by_bound_driver_answers_the_bound_one_with_zero(void)
{
    static const uint32_t table[1] = {0U};
    struct choice_driver *driver = create_by_bound(table, 1U);
    uint32_t value = UINT32_MAX;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_pick(driver, 1U, &value));
    TEST_ASSERT_EQUAL_UINT32(0U, value);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_EXHAUSTED, choice_pick(driver, 2U, &value));
    choice_driver_destroy(driver);
}

static void test_by_bound_driver_refuses_a_bound_of_zero_and_a_null_output(void)
{
    static const uint32_t table[2] = {0U, 1U};
    struct choice_driver *driver = create_by_bound(table, 2U);
    uint32_t value = 91U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT, choice_pick(driver, 0U, &value));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT, choice_pick(driver, 2U, NULL));
    TEST_ASSERT_EQUAL_UINT32(91U, value);
    TEST_ASSERT_FALSE(choice_replay_exhausted(driver));
    choice_driver_destroy(driver);
}

static void test_by_bound_creation_refuses_invalid_arguments_and_clears_the_output(void)
{
    static const uint32_t table[1] = {0U};
    struct choice_driver *driver = (struct choice_driver *)1;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT,
                          choice_create_by_bound(NULL, 1U, &driver));
    TEST_ASSERT_NULL(driver);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_INVALID_ARGUMENT, choice_create_by_bound(table, 1U, NULL));
    driver = (struct choice_driver *)1;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_COUNTER_OVERFLOW,
                          choice_create_by_bound(table, SIZE_MAX, &driver));
    TEST_ASSERT_NULL(driver);
}

#define BY_BOUND_TABLE_ENTRIES   32U
#define BY_BOUND_GENERATED_PICKS 128U

/* Returns the bound of pick `index`. The picks rotate through four classes: the smallest bound, the
 * largest bound of the table, a bound inside it and a bound past it. */
static uint32_t generated_bound(struct input_generator *generator, size_t index)
{
    switch (index % 4U) {
    case 0U:
        return 1U;
    case 1U:
        return BY_BOUND_TABLE_ENTRIES;
    case 2U:
        return 2U + (uint32_t)input_generator_below(generator, BY_BOUND_TABLE_ENTRIES - 2U);
    default:
        return BY_BOUND_TABLE_ENTRIES + 1U +
               (uint32_t)input_generator_below(generator, UINT32_MAX - BY_BOUND_TABLE_ENTRIES);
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

/* Fills `table` so that entry i is below i + 1, as the driver requires. */
static void fill_generated_table(struct input_generator *generator,
                                 uint32_t table[BY_BOUND_TABLE_ENTRIES])
{
    for (uint32_t entry = 0U; entry < BY_BOUND_TABLE_ENTRIES; ++entry) {
        table[entry] = (uint32_t)input_generator_below(generator, (uint64_t)entry + 1U);
    }
}

/* The model is the table itself: a bound inside it is answered with the entry bound - 1, and a
 * bound past it is refused with EXHAUSTED and leaves the output. */
static void expect_picks_follow_the_table(uint64_t seed)
{
    struct input_generator generator = {seed};
    uint32_t table[BY_BOUND_TABLE_ENTRIES];
    struct choice_driver *driver = NULL;
    size_t first_count = 0U;
    size_t last_count = 0U;
    size_t inside_count = 0U;
    size_t past_count = 0U;
    size_t served_count = 0U;

    fill_generated_table(&generator, table);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_by_bound(table, BY_BOUND_TABLE_ENTRIES, &driver));
    for (size_t index = 0U; index < BY_BOUND_GENERATED_PICKS; ++index) {
        const uint32_t bound = generated_bound(&generator, index);
        uint32_t value = UINT32_MAX;
        const enum choice_status status = choice_pick(driver, bound, &value);

        if (bound > BY_BOUND_TABLE_ENTRIES) {
            ++past_count;
            if (status != CHOICE_STATUS_EXHAUSTED || value != UINT32_MAX) {
                fail_generated_case(seed, index);
            }
            continue;
        }
        ++served_count;
        first_count += bound == 1U ? 1U : 0U;
        last_count += bound == BY_BOUND_TABLE_ENTRIES ? 1U : 0U;
        inside_count += bound > 1U && bound < BY_BOUND_TABLE_ENTRIES ? 1U : 0U;
        if (status != CHOICE_STATUS_OK || value != table[bound - 1U]) {
            fail_generated_case(seed, index);
        }
    }
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(served_count, recorded_count);
    ASSERT_CLASS_REACHED(first_count);
    ASSERT_CLASS_REACHED(last_count);
    ASSERT_CLASS_REACHED(inside_count);
    ASSERT_CLASS_REACHED(past_count);
    choice_driver_destroy(driver);
}

static void test_by_bound_picks_follow_the_table_for_three_seeds(void)
{
    expect_picks_follow_the_table(UINT64_C(0x20261028));
    expect_picks_follow_the_table(UINT64_C(0));
    expect_picks_follow_the_table(UINT64_C(0xFFFFFFFFFFFFFFFF));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_by_bound_driver_answers_each_pick_by_its_bound_and_keeps_its_own_copy);
    RUN_TEST(test_by_bound_driver_refuses_a_bound_past_its_table_and_marks_itself_exhausted);
    RUN_TEST(test_by_bound_driver_refuses_an_entry_that_is_not_below_its_bound);
    RUN_TEST(test_by_bound_driver_with_an_empty_table_refuses_its_first_pick);
    RUN_TEST(test_by_bound_driver_answers_the_bound_one_with_zero);
    RUN_TEST(test_by_bound_driver_refuses_a_bound_of_zero_and_a_null_output);
    RUN_TEST(test_by_bound_creation_refuses_invalid_arguments_and_clears_the_output);
    RUN_TEST(test_by_bound_picks_follow_the_table_for_three_seeds);
    return UNITY_END();
}
