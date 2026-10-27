#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <call_stack/call_stack.h>
#include <unity.h>

/* The capture of a call stack. Return addresses differ between builds, so the tests compare
 * captures with each other: two captures through the same calls are equal, and leaving out frames
 * or capacity cuts the same stack. tests/scripts/analysis/test_call_sites.py resolves a capture to
 * function names. */

#define STACK_CAPACITY 64U

void setUp(void)
{
}

void tearDown(void)
{
}

struct capture {
    uint64_t offsets[STACK_CAPACITY];
    size_t count;
};

/* The one call site of call_stack_capture in the tests, with `skip` and `capacity` passed through.
 */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static enum call_stack_status
capture_here(size_t skip, size_t capacity, struct capture *out)
{
    return call_stack_capture(skip, out->offsets, capacity, &out->count);
}

/* Captures through capture_here, from the one call of this function, for each skip and capacity
 * of a test. */
static void capture_from_the_test(size_t skip, size_t capacity, struct capture *out)
{
    TEST_ASSERT_EQUAL_INT(CALL_STACK_STATUS_OK, capture_here(skip, capacity, out));
}

static void expect_equal_tail(const struct capture *full, size_t from, const struct capture *part)
{
    TEST_ASSERT_EQUAL_UINT(full->count - from, part->count);
    TEST_ASSERT_EQUAL_HEX64_ARRAY(&full->offsets[from], part->offsets, part->count);
}

static void test_two_captures_through_the_same_calls_are_equal(void)
{
    struct capture first = {{0U}, 0U};
    struct capture second = {{0U}, 0U};

    for (size_t round = 0U; round < 2U; ++round) {
        capture_from_the_test(0U, STACK_CAPACITY, round == 0U ? &first : &second);
    }
    expect_equal_tail(&first, 0U, &second);
}

/* Skipping 1 leaves out the frame of capture_here, and skipping the whole count leaves nothing;
 * a skip of SIZE_MAX leaves nothing too. */
static void test_skipped_frames_cut_the_start_of_the_stack(void)
{
    struct capture captures[4];
    const size_t skips[4] = {0U, 1U, 0U, SIZE_MAX};

    memset(captures, 0, sizeof(captures));
    for (size_t index = 0U; index < 4U; ++index) {
        const size_t skip = index == 2U ? captures[0].count : skips[index];
        capture_from_the_test(skip, STACK_CAPACITY, &captures[index]);
    }
    expect_equal_tail(&captures[0], 1U, &captures[1]);
    TEST_ASSERT_EQUAL_UINT(0U, captures[2].count);
    TEST_ASSERT_EQUAL_UINT(0U, captures[3].count);
}

/* A capacity of 1 keeps the frame of capture_here, a capacity of the full count keeps the whole
 * stack, and one more keeps no more. A capacity of 0 writes nothing and may pass no array. */
static void test_capacity_cuts_the_end_of_the_stack(void)
{
    struct capture captures[4];
    const size_t fixed_capacities[2] = {STACK_CAPACITY, 1U};
    size_t empty_count = SIZE_MAX;

    memset(captures, 0, sizeof(captures));
    for (size_t index = 0U; index < 4U; ++index) {
        const size_t capacity =
            index < 2U ? fixed_capacities[index] : captures[0].count + (index - 2U);
        capture_from_the_test(0U, capacity, &captures[index]);
    }
    TEST_ASSERT_EQUAL_UINT(1U, captures[1].count);
    TEST_ASSERT_EQUAL_HEX64(captures[0].offsets[0], captures[1].offsets[0]);
    expect_equal_tail(&captures[0], 0U, &captures[2]);
    expect_equal_tail(&captures[0], 0U, &captures[3]);
    TEST_ASSERT_EQUAL_INT(CALL_STACK_STATUS_OK, call_stack_capture(0U, NULL, 0U, &empty_count));
    TEST_ASSERT_EQUAL_UINT(0U, empty_count);
}

static void test_capture_refuses_a_null_count_and_a_null_array_with_capacity(void)
{
    uint64_t offsets[1] = {7U};
    size_t count = 9U;

    TEST_ASSERT_EQUAL_INT(CALL_STACK_STATUS_INVALID_ARGUMENT,
                          call_stack_capture(0U, offsets, 1U, NULL));
    TEST_ASSERT_EQUAL_UINT64(7U, offsets[0]);
    TEST_ASSERT_EQUAL_INT(CALL_STACK_STATUS_INVALID_ARGUMENT,
                          call_stack_capture(0U, NULL, 1U, &count));
    TEST_ASSERT_EQUAL_UINT(9U, count);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_two_captures_through_the_same_calls_are_equal);
    RUN_TEST(test_skipped_frames_cut_the_start_of_the_stack);
    RUN_TEST(test_capacity_cuts_the_end_of_the_stack);
    RUN_TEST(test_capture_refuses_a_null_count_and_a_null_array_with_capacity);
    return UNITY_END();
}
