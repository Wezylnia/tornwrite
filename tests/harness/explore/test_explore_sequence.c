#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <explore/explore.h>
#include <scan/scan.h>
#include <unity.h>

#include "input_generator.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_successor_raises_the_last_value_that_can_grow(void)
{
    const uint32_t values[2] = {0U, 0U};
    const uint32_t bounds[2] = {2U, 2U};
    const uint32_t expected[2] = {0U, 1U};
    uint32_t next[2] = {9U, 9U};
    size_t next_count = 9U;
    bool done = true;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_next_sequence(values, bounds, 2U, next, 2U, &next_count, &done));
    TEST_ASSERT_FALSE(done);
    TEST_ASSERT_EQUAL_UINT(2U, next_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, next, 2U);
}

static void test_successor_drops_the_values_after_the_raised_one(void)
{
    const uint32_t values[2] = {0U, 1U};
    const uint32_t bounds[2] = {2U, 2U};
    const uint32_t expected[1] = {1U};
    uint32_t next[2] = {9U, 9U};
    size_t next_count = 9U;
    bool done = true;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_next_sequence(values, bounds, 2U, next, 2U, &next_count, &done));
    TEST_ASSERT_FALSE(done);
    TEST_ASSERT_EQUAL_UINT(1U, next_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, next, 1U);
}

static void test_successor_skips_a_value_at_its_bound(void)
{
    const uint32_t values[2] = {0U, 2U};
    const uint32_t bounds[2] = {3U, 3U};
    const uint32_t expected[1] = {1U};
    uint32_t next[2] = {9U, 9U};
    size_t next_count = 9U;
    bool done = true;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_next_sequence(values, bounds, 2U, next, 2U, &next_count, &done));
    TEST_ASSERT_FALSE(done);
    TEST_ASSERT_EQUAL_UINT(1U, next_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, next, 1U);
}

static void test_successor_raises_a_value_below_a_larger_bound(void)
{
    const uint32_t values[2] = {0U, 2U};
    const uint32_t bounds[2] = {3U, 4U};
    const uint32_t expected[2] = {0U, 3U};
    uint32_t next[2] = {9U, 9U};
    size_t next_count = 9U;
    bool done = true;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_next_sequence(values, bounds, 2U, next, 2U, &next_count, &done));
    TEST_ASSERT_FALSE(done);
    TEST_ASSERT_EQUAL_UINT(2U, next_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, next, 2U);
}

static void test_exploration_is_done_when_no_value_can_grow(void)
{
    const uint32_t values[2] = {1U, 1U};
    const uint32_t bounds[2] = {2U, 2U};
    uint32_t next[2] = {9U, 9U};
    size_t next_count = 9U;
    bool done = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_next_sequence(values, bounds, 2U, next, 2U, &next_count, &done));
    TEST_ASSERT_TRUE(done);
    TEST_ASSERT_EQUAL_UINT(0U, next_count);
}

static void test_empty_sequence_is_done(void)
{
    uint32_t next[1] = {9U};
    size_t next_count = 9U;
    bool done = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_next_sequence(NULL, NULL, 0U, next, 1U, &next_count, &done));
    TEST_ASSERT_TRUE(done);
    TEST_ASSERT_EQUAL_UINT(0U, next_count);
}

static void test_capacity_below_the_sequence_length_is_rejected(void)
{
    const uint32_t values[2] = {0U, 0U};
    const uint32_t bounds[2] = {2U, 2U};
    uint32_t next[1] = {9U};
    size_t next_count = 0U;
    bool done = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_next_sequence(values, bounds, 2U, next, 1U, &next_count, &done));
}

static void test_null_arguments_are_rejected(void)
{
    const uint32_t values[1] = {0U};
    const uint32_t bounds[1] = {2U};
    uint32_t next[1] = {9U};
    size_t next_count = 0U;
    bool done = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_next_sequence(NULL, bounds, 1U, next, 1U, &next_count, &done));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_next_sequence(values, NULL, 1U, next, 1U, &next_count, &done));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_next_sequence(values, bounds, 1U, NULL, 1U, &next_count, &done));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_next_sequence(values, bounds, 1U, next, 1U, NULL, &done));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_next_sequence(values, bounds, 1U, next, 1U, &next_count, NULL));
}

static void test_single_value_grows_below_its_bound(void)
{
    const uint32_t values[1] = {0U};
    const uint32_t bounds[1] = {2U};
    const uint32_t expected[1] = {1U};
    uint32_t next[1] = {9U};
    size_t next_count = 9U;
    bool done = true;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_next_sequence(values, bounds, 1U, next, 1U, &next_count, &done));
    TEST_ASSERT_FALSE(done);
    TEST_ASSERT_EQUAL_UINT(1U, next_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, next, 1U);
}

static void test_single_value_at_its_bound_is_done(void)
{
    const uint32_t values[1] = {1U};
    const uint32_t bounds[1] = {2U};
    uint32_t next[1] = {9U};
    size_t next_count = 9U;
    bool done = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_next_sequence(values, bounds, 1U, next, 1U, &next_count, &done));
    TEST_ASSERT_TRUE(done);
    TEST_ASSERT_EQUAL_UINT(0U, next_count);
}

static void test_bound_of_one_admits_only_the_value_zero(void)
{
    const uint32_t values[1] = {0U};
    const uint32_t bounds[1] = {1U};
    uint32_t next[1] = {9U};
    size_t next_count = 9U;
    bool done = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_next_sequence(values, bounds, 1U, next, 1U, &next_count, &done));
    TEST_ASSERT_TRUE(done);
    TEST_ASSERT_EQUAL_UINT(0U, next_count);
}

static void test_largest_value_grows_below_the_largest_bound(void)
{
    const uint32_t values[1] = {UINT32_MAX - 2U};
    const uint32_t bounds[1] = {UINT32_MAX};
    const uint32_t expected[1] = {UINT32_MAX - 1U};
    uint32_t next[1] = {9U};
    size_t next_count = 9U;
    bool done = true;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_next_sequence(values, bounds, 1U, next, 1U, &next_count, &done));
    TEST_ASSERT_FALSE(done);
    TEST_ASSERT_EQUAL_UINT(1U, next_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, next, 1U);
}

static void test_largest_value_at_the_largest_bound_is_done(void)
{
    const uint32_t values[1] = {UINT32_MAX - 1U};
    const uint32_t bounds[1] = {UINT32_MAX};
    uint32_t next[1] = {9U};
    size_t next_count = 9U;
    bool done = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_next_sequence(values, bounds, 1U, next, 1U, &next_count, &done));
    TEST_ASSERT_TRUE(done);
    TEST_ASSERT_EQUAL_UINT(0U, next_count);
}

static void test_empty_sequence_needs_no_capacity(void)
{
    uint32_t next[1] = {9U};
    size_t next_count = 9U;
    bool done = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_next_sequence(NULL, NULL, 0U, next, 0U, &next_count, &done));
    TEST_ASSERT_TRUE(done);
    TEST_ASSERT_EQUAL_UINT(0U, next_count);
}

/* Runs the depth-first walk over a tree of two picks with bounds 2 and 3, where every run records
 * both picks. The walk must visit the six sequences in lexicographic order and then stop. */
static void test_successive_runs_visit_every_sequence_of_a_tree_once_in_order(void)
{
    const uint32_t bounds[2] = {2U, 3U};
    const uint32_t expected[6][2] = {{0U, 0U}, {0U, 1U}, {0U, 2U}, {1U, 0U}, {1U, 1U}, {1U, 2U}};
    uint32_t current[2] = {0U, 0U};
    size_t current_count = 2U;
    size_t visited = 0U;
    bool done = false;

    while (!done) {
        if (visited == 6U) {
            TEST_FAIL_MESSAGE("the walk visits more sequences than the tree holds");
        }
        TEST_ASSERT_EQUAL_UINT32(expected[visited][0], current[0]);
        TEST_ASSERT_EQUAL_UINT32(expected[visited][1], current[1]);
        ++visited;
        uint32_t next[2] = {0U, 0U};
        size_t next_count = 0U;
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_next_sequence(current, bounds, current_count,
                                                                    next, 2U, &next_count, &done));
        if (!done) {
            current[0] = next[0];
            current[1] = next[1];
            current_count = next_count;
            if (current_count == 1U) {
                /* A run that records only one pick is followed by a zero pick, as the prefix
                 * driver supplies it; the walk continues from that recorded sequence. */
                current[1] = 0U;
                current_count = 2U;
            }
        }
    }
    TEST_ASSERT_EQUAL_UINT(6U, visited);
}

/* Picks per generated sequence, the largest bound of a pick, and the generated cases per seed. */
#define GENERATED_SEED_COUNT     3U
#define GENERATED_CASES_PER_SEED 200U
#define GENERATED_MAX_COUNT      4U
#define GENERATED_MAX_BOUND      4U

/* The classes of a successor: no value can grow, the last value grows, or an earlier value grows.
 */
enum successor_class {
    SUCCESSOR_EXHAUSTED,
    SUCCESSOR_GROWS_LAST,
    SUCCESSOR_GROWS_EARLIER,
    SUCCESSOR_CLASS_COUNT,
};

/* Fails the test with the seed and the case index of a generated case that breaks its rule. */
static void fail_generated_case(uint64_t seed, size_t case_index)
{
    char message[64];
    (void)snprintf(message, sizeof(message), "seed %llu, case %zu", (unsigned long long)seed,
                   case_index);
    TEST_FAIL_MESSAGE(message);
}

/* Draws one to GENERATED_MAX_COUNT picks, each with a bound of one to GENERATED_MAX_BOUND and a
 * value below that bound. Returns the number of picks. */
static size_t draw_sequence(struct input_generator *generator, uint32_t *values, uint32_t *bounds)
{
    const size_t count = 1U + (size_t)input_generator_below(generator, GENERATED_MAX_COUNT);
    for (size_t index = 0U; index < count; ++index) {
        bounds[index] = 1U + (uint32_t)input_generator_below(generator, GENERATED_MAX_BOUND);
        values[index] = (uint32_t)input_generator_below(generator, bounds[index]);
    }
    return count;
}

/* Tells whether no value of the sequence can grow below its bound. */
static bool no_value_can_grow(const uint32_t *values, const uint32_t *bounds, size_t count)
{
    for (size_t index = 0U; index < count; ++index) {
        if (values[index] + 1U < bounds[index]) {
            return false;
        }
    }
    return true;
}

/* Tells whether `next` is the successor that the depth-first rule gives `values`: it keeps the
 * values before its last index, that index holds its value plus one, and no later index can grow.
 */
static bool is_successor(const uint32_t *values, const uint32_t *bounds, size_t count,
                         const uint32_t *next, size_t next_count)
{
    if (next_count == 0U || next_count > count) {
        return false;
    }
    const size_t last = next_count - 1U;
    if (values[last] + 1U >= bounds[last] || next[last] != values[last] + 1U) {
        return false;
    }
    for (size_t index = 0U; index < last; ++index) {
        if (next[index] != values[index]) {
            return false;
        }
    }
    return no_value_can_grow(values + last + 1U, bounds + last + 1U, count - last - 1U);
}

/* Checks the successor of one generated sequence and returns the class that it falls into. */
static enum successor_class check_generated_successor(uint64_t seed, size_t case_index,
                                                      const uint32_t *values,
                                                      const uint32_t *bounds, size_t count)
{
    uint32_t next[GENERATED_MAX_COUNT] = {0U};
    size_t next_count = 0U;
    bool done = false;
    if (explore_next_sequence(values, bounds, count, next, GENERATED_MAX_COUNT, &next_count,
                              &done) != SCAN_STATUS_OK) {
        fail_generated_case(seed, case_index);
    }
    if (no_value_can_grow(values, bounds, count)) {
        if (!done || next_count != 0U) {
            fail_generated_case(seed, case_index);
        }
        return SUCCESSOR_EXHAUSTED;
    }
    if (done || !is_successor(values, bounds, count, next, next_count)) {
        fail_generated_case(seed, case_index);
    }
    return next_count == count ? SUCCESSOR_GROWS_LAST : SUCCESSOR_GROWS_EARLIER;
}

/* Checks the successors of generated sequences from three fixed seeds against the depth-first rule.
 * The draws reach each class of successor. */
static void test_successor_follows_the_depth_first_rule_for_generated_sequences(void)
{
    const uint64_t seeds[GENERATED_SEED_COUNT] = {UINT64_C(0x20261018), UINT64_C(0),
                                                  UINT64_C(0xFFFFFFFFFFFFFFFF)};
    bool reached[SUCCESSOR_CLASS_COUNT] = {false};
    for (size_t seed_index = 0U; seed_index < GENERATED_SEED_COUNT; ++seed_index) {
        struct input_generator generator = {seeds[seed_index]};
        for (size_t case_index = 0U; case_index < GENERATED_CASES_PER_SEED; ++case_index) {
            uint32_t values[GENERATED_MAX_COUNT] = {0U};
            uint32_t bounds[GENERATED_MAX_COUNT] = {0U};
            const size_t count = draw_sequence(&generator, values, bounds);
            const enum successor_class outcome =
                check_generated_successor(seeds[seed_index], case_index, values, bounds, count);
            reached[outcome] = true;
        }
    }
    TEST_ASSERT_TRUE(reached[SUCCESSOR_EXHAUSTED]);
    TEST_ASSERT_TRUE(reached[SUCCESSOR_GROWS_LAST]);
    TEST_ASSERT_TRUE(reached[SUCCESSOR_GROWS_EARLIER]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_successor_raises_the_last_value_that_can_grow);
    RUN_TEST(test_successor_drops_the_values_after_the_raised_one);
    RUN_TEST(test_successor_skips_a_value_at_its_bound);
    RUN_TEST(test_successor_raises_a_value_below_a_larger_bound);
    RUN_TEST(test_exploration_is_done_when_no_value_can_grow);
    RUN_TEST(test_empty_sequence_is_done);
    RUN_TEST(test_capacity_below_the_sequence_length_is_rejected);
    RUN_TEST(test_null_arguments_are_rejected);
    RUN_TEST(test_single_value_grows_below_its_bound);
    RUN_TEST(test_single_value_at_its_bound_is_done);
    RUN_TEST(test_bound_of_one_admits_only_the_value_zero);
    RUN_TEST(test_largest_value_grows_below_the_largest_bound);
    RUN_TEST(test_largest_value_at_the_largest_bound_is_done);
    RUN_TEST(test_empty_sequence_needs_no_capacity);
    RUN_TEST(test_successive_runs_visit_every_sequence_of_a_tree_once_in_order);
    RUN_TEST(test_successor_follows_the_depth_first_rule_for_generated_sequences);
    return UNITY_END();
}
