/* scan_cli_parse_weights: a list of exactly `count` values in the syntax of the choice argument.
 * The syntax itself, its refusals and its file form are tested with scan_cli_parse_choice_argument
 * in test_arguments.c; these tests pin what the function adds: the equal length, the copy into the
 * output, and the unchanged output on a refusal for another length. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <unity.h>

#include "scan_cli.h"

#define WEIGHT_COUNT   9U
#define UNSET_WEIGHT   7U
#define SENTINEL_COUNT 3U

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_weights_read_the_nine_weights_of_a_mix_in_order(void)
{
    static const uint32_t expected[WEIGHT_COUNT] = {6U, 6U, 3U, 2U, 2U, 3U, 4U, 3U, 1U};
    uint32_t weights[WEIGHT_COUNT] = {0U};

    TEST_ASSERT_TRUE(scan_cli_parse_weights("6,6,3,2,2,3,4,3,1", weights, WEIGHT_COUNT));
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, weights, WEIGHT_COUNT);
}

static void test_weights_read_one_value_at_both_ends_of_the_range(void)
{
    uint32_t weight = UNSET_WEIGHT;

    TEST_ASSERT_TRUE(scan_cli_parse_weights("0", &weight, 1U));
    TEST_ASSERT_EQUAL_UINT32(0U, weight);
    TEST_ASSERT_TRUE(scan_cli_parse_weights("4294967295", &weight, 1U));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, weight);
}

/* A list one value short or one value long is refused, as is the empty list for one value and a
 * value for none, and the output keeps the sentinel. */
static void test_weights_refuse_a_list_of_another_length_and_keep_the_output(void)
{
    static const char *const texts[] = {"6,6,3,2,2,3,4,3", "6,6,3,2,2,3,4,3,1,1", "", "1"};
    static const size_t counts[] = {WEIGHT_COUNT, WEIGHT_COUNT, 1U, 0U};
    uint32_t weights[WEIGHT_COUNT];

    for (size_t index = 0U; index < sizeof(counts) / sizeof(counts[0]); ++index) {
        for (size_t slot = 0U; slot < WEIGHT_COUNT; ++slot) {
            weights[slot] = UNSET_WEIGHT;
        }
        TEST_ASSERT_FALSE_MESSAGE(scan_cli_parse_weights(texts[index], weights, counts[index]),
                                  texts[index]);
        for (size_t slot = 0U; slot < WEIGHT_COUNT; ++slot) {
            TEST_ASSERT_EQUAL_UINT32_MESSAGE(UNSET_WEIGHT, weights[slot], texts[index]);
        }
    }
}

static void test_weights_accept_the_empty_list_for_a_count_of_zero(void)
{
    uint32_t weights[SENTINEL_COUNT] = {UNSET_WEIGHT, UNSET_WEIGHT, UNSET_WEIGHT};
    static const uint32_t expected[SENTINEL_COUNT] = {UNSET_WEIGHT, UNSET_WEIGHT, UNSET_WEIGHT};

    TEST_ASSERT_TRUE(scan_cli_parse_weights("", weights, 0U));
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, weights, SENTINEL_COUNT);
}

static void test_weights_read_a_file_named_after_the_at_sign(void)
{
    static const char path[] = "scan-cli-weights-test.txt";
    static const uint32_t expected[3] = {3U, 1U, 4U};
    char argument[sizeof(path) + 1U] = {0};
    uint32_t weights[3] = {0U};
    FILE *file = fopen(path, "wb");

    TEST_ASSERT_NOT_NULL(file);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_UINT(6U, fwrite("3,1,4\n", 1U, 6U, file));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(file));
    argument[0] = '@';
    memcpy(&argument[1], path, sizeof(path));
    TEST_ASSERT_TRUE(scan_cli_parse_weights(argument, weights, 3U));
    TEST_ASSERT_EQUAL_UINT32_ARRAY(expected, weights, 3U);
    TEST_ASSERT_EQUAL_INT(0, remove(path));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_weights_read_the_nine_weights_of_a_mix_in_order);
    RUN_TEST(test_weights_read_one_value_at_both_ends_of_the_range);
    RUN_TEST(test_weights_refuse_a_list_of_another_length_and_keep_the_output);
    RUN_TEST(test_weights_accept_the_empty_list_for_a_count_of_zero);
    RUN_TEST(test_weights_read_a_file_named_after_the_at_sign);
    return UNITY_END();
}
