/* Checks the presence model of adapter_count_absent_operations and its refusals of key ids outside
 * the key count. A get or a delete of a key that is not present at that point counts as absent. */

#include <stddef.h>
#include <stdint.h>

#include <unity.h>
#include <workload/workload.h>

#include "adapter_workload.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_absent_counts_follow_the_presence_model(void)
{
    const struct wl_operation operations[] = {
        {WL_OPERATION_GET, 0U, 0U},    /* absent: nothing is put yet */
        {WL_OPERATION_PUT, 0U, 1U},    /* the key becomes present */
        {WL_OPERATION_DELETE, 0U, 0U}, /* present: the key is removed */
        {WL_OPERATION_DELETE, 0U, 0U}, /* absent: the key was already removed */
        {WL_OPERATION_GET, 0U, 0U},    /* absent */
        {WL_OPERATION_GET, 1U, 0U},    /* absent: key 1 was never put */
        {WL_OPERATION_PUT, 1U, 1U},    /* the key becomes present */
        {WL_OPERATION_GET, 1U, 0U},    /* present */
    };
    size_t absent_gets = 0U;
    size_t absent_deletes = 0U;
    TEST_ASSERT_TRUE(
        adapter_count_absent_operations(operations, 8U, 2U, &absent_gets, &absent_deletes));
    TEST_ASSERT_EQUAL_UINT64(3U, absent_gets);
    TEST_ASSERT_EQUAL_UINT64(1U, absent_deletes);
}

static void test_absent_counts_refuse_a_key_outside_the_range(void)
{
    const struct wl_operation last_key[] = {{WL_OPERATION_GET, 1U, 0U}};
    const struct wl_operation past_last_key[] = {{WL_OPERATION_GET, 2U, 0U}};
    size_t absent_gets = 7U;
    size_t absent_deletes = 9U;
    TEST_ASSERT_TRUE(
        adapter_count_absent_operations(last_key, 1U, 2U, &absent_gets, &absent_deletes));
    TEST_ASSERT_EQUAL_UINT64(1U, absent_gets);
    TEST_ASSERT_EQUAL_UINT64(0U, absent_deletes);

    absent_gets = 7U;
    absent_deletes = 9U;
    TEST_ASSERT_FALSE(
        adapter_count_absent_operations(past_last_key, 1U, 2U, &absent_gets, &absent_deletes));
    TEST_ASSERT_EQUAL_UINT64(7U, absent_gets);
    TEST_ASSERT_EQUAL_UINT64(9U, absent_deletes);
}

static void test_absent_counts_refuse_a_key_count_above_the_capacity(void)
{
    const struct wl_operation operations[] = {{WL_OPERATION_GET, 0U, 0U}};
    size_t absent_gets = 0U;
    size_t absent_deletes = 0U;
    TEST_ASSERT_TRUE(
        adapter_count_absent_operations(operations, 0U, 64U, &absent_gets, &absent_deletes));
    TEST_ASSERT_FALSE(
        adapter_count_absent_operations(operations, 0U, 65U, &absent_gets, &absent_deletes));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_absent_counts_follow_the_presence_model);
    RUN_TEST(test_absent_counts_refuse_a_key_outside_the_range);
    RUN_TEST(test_absent_counts_refuse_a_key_count_above_the_capacity);
    return UNITY_END();
}
