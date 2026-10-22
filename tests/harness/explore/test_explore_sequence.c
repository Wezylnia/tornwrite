#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <explore/explore.h>
#include <scan/scan.h>
#include <unity.h>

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
        TEST_ASSERT_LESS_THAN_UINT(6U, visited);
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
    RUN_TEST(test_successive_runs_visit_every_sequence_of_a_tree_once_in_order);
    return UNITY_END();
}
