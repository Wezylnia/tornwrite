#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <scan/scan.h>
#include <unity.h>

#include "scan_cli.h"

/* The diagnostics that the parser writes are not part of the parser's result, so no test reads
 * them. */

void setUp(void)
{
}

void tearDown(void)
{
}

/* Parses `text` into `word`, which starts filled with 0xA5 bytes, and returns the parser's result.
 */
static bool parse_plan_word(const char *text, struct scan_cli_plan_word *word)
{
    memset(word, 0xA5, sizeof(*word));
    return scan_cli_parse_plan_word(text, word);
}

/* Checks that a refused word is left as it was: it still holds the 0xA5 bytes it started with. */
static void expect_word_unchanged(const struct scan_cli_plan_word *word)
{
    struct scan_cli_plan_word untouched;
    memset(&untouched, 0xA5, sizeof(untouched));
    TEST_ASSERT_EQUAL_MEMORY(&untouched, word, sizeof(untouched));
}

/* The word plan=<count> gives a reached plan with that filler put count, and zero is a count. */
static void test_plan_word_takes_a_filler_count(void)
{
    struct scan_cli_plan_word word;

    TEST_ASSERT_TRUE(parse_plan_word("plan=0", &word));
    TEST_ASSERT_TRUE(word.reached);
    TEST_ASSERT_EQUAL_UINT32(0U, word.filler_put_count);
    TEST_ASSERT_TRUE(parse_plan_word("plan=1167", &word));
    TEST_ASSERT_TRUE(word.reached);
    TEST_ASSERT_EQUAL_UINT32(1167U, word.filler_put_count);
}

/* The word plan=none gives a plan that is not reached, with no filler put count. */
static void test_plan_word_takes_none_as_an_unreached_plan(void)
{
    struct scan_cli_plan_word word;

    TEST_ASSERT_TRUE(parse_plan_word("plan=none", &word));
    TEST_ASSERT_FALSE(word.reached);
    TEST_ASSERT_EQUAL_UINT32(0U, word.filler_put_count);
}

/* The largest count is 4096, the value of SCAN_PRELOAD_MAX_FILLER_PUTS in scan.h. */
static void test_plan_word_takes_the_largest_filler_count(void)
{
    struct scan_cli_plan_word word;

    TEST_ASSERT_TRUE(parse_plan_word("plan=4096", &word));
    TEST_ASSERT_TRUE(word.reached);
    TEST_ASSERT_EQUAL_UINT32(4096U, word.filler_put_count);
}

/* A count of 4097 is above the largest, and the word is refused as a usage error. */
static void test_plan_word_refuses_a_count_above_the_largest(void)
{
    struct scan_cli_plan_word word;

    TEST_ASSERT_FALSE(parse_plan_word("plan=4097", &word));
    expect_word_unchanged(&word);
}

/* The word plan= with no value is a usage error. */
static void test_plan_word_refuses_an_empty_value(void)
{
    struct scan_cli_plan_word word;

    TEST_ASSERT_FALSE(parse_plan_word("plan=", &word));
    expect_word_unchanged(&word);
}

/* A count with a sign is a usage error. */
static void test_plan_word_refuses_a_negative_count(void)
{
    struct scan_cli_plan_word word;

    TEST_ASSERT_FALSE(parse_plan_word("plan=-1", &word));
    expect_word_unchanged(&word);
}

/* A value that is neither none nor a decimal count is a usage error. */
static void test_plan_word_refuses_a_non_numeric_value(void)
{
    struct scan_cli_plan_word word;

    TEST_ASSERT_FALSE(parse_plan_word("plan=x", &word));
    expect_word_unchanged(&word);
}

/* Text without the prefix is not a plan word, and it is refused. */
static void test_plan_word_refuses_text_without_the_prefix(void)
{
    struct scan_cli_plan_word word;

    TEST_ASSERT_FALSE(parse_plan_word("1167", &word));
    expect_word_unchanged(&word);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_plan_word_takes_a_filler_count);
    RUN_TEST(test_plan_word_takes_none_as_an_unreached_plan);
    RUN_TEST(test_plan_word_takes_the_largest_filler_count);
    RUN_TEST(test_plan_word_refuses_a_count_above_the_largest);
    RUN_TEST(test_plan_word_refuses_an_empty_value);
    RUN_TEST(test_plan_word_refuses_a_negative_count);
    RUN_TEST(test_plan_word_refuses_a_non_numeric_value);
    RUN_TEST(test_plan_word_refuses_text_without_the_prefix);
    return UNITY_END();
}
