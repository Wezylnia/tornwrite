#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <scan/scan.h>
#include <unity.h>

#include "state_set.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_insert_reports_a_new_key_once(void)
{
    struct explore_state_set *set = NULL;
    bool inserted = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_create(&set));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_insert(set, 5U, &inserted));
    TEST_ASSERT_TRUE(inserted);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_insert(set, 5U, &inserted));
    TEST_ASSERT_FALSE(inserted);
    TEST_ASSERT_EQUAL_UINT(1U, explore_state_set_count(set));
    explore_state_set_destroy(set);
}

/* Inserts many keys so that the set grows, then checks that each key is still present. */
static void test_set_grows_and_keeps_every_key(void)
{
    const size_t key_count = 1000U;
    struct explore_state_set *set = NULL;
    bool inserted = false;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_create(&set));
    for (size_t index = 0U; index < key_count; ++index) {
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_insert(
                                                  set, ((uint64_t)index * 7919U) + 1U, &inserted));
        TEST_ASSERT_TRUE(inserted);
    }
    TEST_ASSERT_EQUAL_UINT(key_count, explore_state_set_count(set));
    for (size_t index = 0U; index < key_count; ++index) {
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_state_set_insert(
                                                  set, ((uint64_t)index * 7919U) + 1U, &inserted));
        TEST_ASSERT_FALSE(inserted);
    }
    TEST_ASSERT_EQUAL_UINT(key_count, explore_state_set_count(set));
    explore_state_set_destroy(set);
}

static void test_destroy_accepts_null(void)
{
    explore_state_set_destroy(NULL);
}

static void test_state_key_depends_on_each_part_of_the_state(void)
{
    const uint8_t first_value[2] = {0x01U, 0x02U};
    const uint8_t second_value[2] = {0x01U, 0x03U};
    const uint64_t base = explore_state_key(7U, true, first_value, 2U);

    TEST_ASSERT_TRUE(base == explore_state_key(7U, true, first_value, 2U));
    TEST_ASSERT_TRUE(base != explore_state_key(8U, true, first_value, 2U));
    TEST_ASSERT_TRUE(base != explore_state_key(7U, true, second_value, 2U));
    TEST_ASSERT_TRUE(base != explore_state_key(7U, true, first_value, 1U));
    TEST_ASSERT_TRUE(base != explore_state_key(7U, false, first_value, 2U));
}

static void test_absent_value_contributes_no_value_bytes(void)
{
    const uint8_t first_value[2] = {0x01U, 0x02U};
    const uint8_t second_value[2] = {0x09U, 0x0AU};

    TEST_ASSERT_TRUE(explore_state_key(3U, false, first_value, 0U) ==
                     explore_state_key(3U, false, second_value, 0U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_insert_reports_a_new_key_once);
    RUN_TEST(test_set_grows_and_keeps_every_key);
    RUN_TEST(test_destroy_accepts_null);
    RUN_TEST(test_state_key_depends_on_each_part_of_the_state);
    RUN_TEST(test_absent_value_contributes_no_value_bytes);
    return UNITY_END();
}
