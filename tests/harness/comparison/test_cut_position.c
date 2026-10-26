/* The cut positions of the comparison. Position j, from 1 to 16, is the first successful put at or
 * after the threshold of j, and its cut lies at the middle flash operation of that put. Every
 * expected value is derived by hand from the threshold and the middle-operation rule. */

#include <stddef.h>
#include <stdint.h>

#include <comparison/comparison.h>

#include "unity.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* Builds a step from literal fields. */
static struct comparison_step make_step(enum comparison_step_kind kind, uint64_t operation_index,
                                        enum kv_status status, uint64_t first_operation,
                                        uint64_t flash_operation_count)
{
    struct comparison_step step = {0};

    step.kind = kind;
    step.operation_index = operation_index;
    step.status = status;
    step.first_operation = first_operation;
    step.work.operation_count = flash_operation_count;
    return step;
}

void test_threshold_of_first_position_over_two_thousand_operations_is_117(void)
{
    TEST_ASSERT_EQUAL_UINT64(117U, comparison_cut_threshold(1U, 2000U));
}

void test_threshold_of_last_position_over_two_thousand_operations_is_1882(void)
{
    TEST_ASSERT_EQUAL_UINT64(1882U, comparison_cut_threshold(16U, 2000U));
}

void test_threshold_is_exact_when_operations_divide_evenly_by_divisions(void)
{
    TEST_ASSERT_EQUAL_UINT64(10U, comparison_cut_threshold(5U, 34U));
}

void test_cut_operation_of_odd_step_is_its_middle_operation(void)
{
    struct comparison_step step = make_step(COMPARISON_STEP_PUT, 4U, KV_STATUS_OK, 12U, 5U);

    TEST_ASSERT_EQUAL_UINT64(15U, comparison_cut_operation_index(&step));
}

void test_cut_operation_of_even_step_is_its_first_half_operation(void)
{
    struct comparison_step first = make_step(COMPARISON_STEP_PUT, 1U, KV_STATUS_OK, 0U, 2U);
    struct comparison_step second = make_step(COMPARISON_STEP_PUT, 2U, KV_STATUS_OK, 8U, 6U);

    TEST_ASSERT_EQUAL_UINT64(1U, comparison_cut_operation_index(&first));
    TEST_ASSERT_EQUAL_UINT64(11U, comparison_cut_operation_index(&second));
}

void test_cut_operation_of_single_operation_step_is_that_operation(void)
{
    struct comparison_step step = make_step(COMPARISON_STEP_PUT, 3U, KV_STATUS_OK, 8U, 1U);

    TEST_ASSERT_EQUAL_UINT64(9U, comparison_cut_operation_index(&step));
}

void test_cut_step_is_first_successful_put_at_or_after_threshold(void)
{
    struct comparison_step steps[5];
    size_t step_index = 99U;

    steps[0] = make_step(COMPARISON_STEP_GET, 0U, KV_STATUS_OK, 0U, 2U);
    steps[1] = make_step(COMPARISON_STEP_PUT, 1U, KV_STATUS_OK, 2U, 6U);
    steps[2] = make_step(COMPARISON_STEP_PUT, 2U, KV_STATUS_NO_SPACE, 8U, 1U);
    steps[3] = make_step(COMPARISON_STEP_DELETE, 3U, KV_STATUS_OK, 9U, 3U);
    steps[4] = make_step(COMPARISON_STEP_PUT, 4U, KV_STATUS_OK, 12U, 5U);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_find_cut_step(steps, 5U, 34U, 1U, &step_index));
    TEST_ASSERT_EQUAL_UINT64(4U, step_index);
    step_index = 99U;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_find_cut_step(steps, 5U, 34U, 2U, &step_index));
    TEST_ASSERT_EQUAL_UINT64(4U, step_index);
}

void test_cut_step_is_not_found_past_the_last_successful_put(void)
{
    struct comparison_step steps[5];
    size_t step_index = 99U;

    steps[0] = make_step(COMPARISON_STEP_GET, 0U, KV_STATUS_OK, 0U, 2U);
    steps[1] = make_step(COMPARISON_STEP_PUT, 1U, KV_STATUS_OK, 2U, 6U);
    steps[2] = make_step(COMPARISON_STEP_PUT, 2U, KV_STATUS_NO_SPACE, 8U, 1U);
    steps[3] = make_step(COMPARISON_STEP_DELETE, 3U, KV_STATUS_OK, 9U, 3U);
    steps[4] = make_step(COMPARISON_STEP_PUT, 4U, KV_STATUS_OK, 12U, 5U);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_NO_CUT_STEP,
                      comparison_find_cut_step(steps, 5U, 34U, 3U, &step_index));
    TEST_ASSERT_EQUAL_UINT64(99U, step_index);
}

void test_cut_step_skips_a_put_without_flash_operations(void)
{
    struct comparison_step steps[2];
    size_t step_index = 99U;

    steps[0] = make_step(COMPARISON_STEP_PUT, 1U, KV_STATUS_OK, 0U, 0U);
    steps[1] = make_step(COMPARISON_STEP_PUT, 2U, KV_STATUS_OK, 0U, 2U);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK,
                      comparison_find_cut_step(steps, 2U, 17U, 1U, &step_index));
    TEST_ASSERT_EQUAL_UINT64(1U, step_index);
}

void test_cut_position_outside_one_to_sixteen_is_rejected(void)
{
    struct comparison_step steps[1];
    size_t step_index = 99U;

    steps[0] = make_step(COMPARISON_STEP_PUT, 0U, KV_STATUS_OK, 0U, 2U);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_find_cut_step(steps, 1U, 34U, 0U, &step_index));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_find_cut_step(steps, 1U, 34U, 17U, &step_index));
    TEST_ASSERT_EQUAL_UINT64(99U, step_index);
}

void test_null_arguments_of_cut_search_are_rejected(void)
{
    struct comparison_step steps[1];
    size_t step_index = 99U;

    steps[0] = make_step(COMPARISON_STEP_PUT, 0U, KV_STATUS_OK, 0U, 2U);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_find_cut_step(NULL, 1U, 34U, 1U, &step_index));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_find_cut_step(steps, 1U, 34U, 1U, NULL));
    TEST_ASSERT_EQUAL_UINT64(99U, step_index);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_threshold_of_first_position_over_two_thousand_operations_is_117);
    RUN_TEST(test_threshold_of_last_position_over_two_thousand_operations_is_1882);
    RUN_TEST(test_threshold_is_exact_when_operations_divide_evenly_by_divisions);
    RUN_TEST(test_cut_operation_of_odd_step_is_its_middle_operation);
    RUN_TEST(test_cut_operation_of_even_step_is_its_first_half_operation);
    RUN_TEST(test_cut_operation_of_single_operation_step_is_that_operation);
    RUN_TEST(test_cut_step_is_first_successful_put_at_or_after_threshold);
    RUN_TEST(test_cut_step_is_not_found_past_the_last_successful_put);
    RUN_TEST(test_cut_step_skips_a_put_without_flash_operations);
    RUN_TEST(test_cut_position_outside_one_to_sixteen_is_rejected);
    RUN_TEST(test_null_arguments_of_cut_search_are_rejected);
    return UNITY_END();
}
