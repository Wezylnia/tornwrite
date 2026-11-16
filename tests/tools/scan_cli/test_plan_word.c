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

/* The arguments of an exploration: its eight positional arguments, then the words from index 8 on,
 * which hold the plan word plan=7. A test that needs a plan word before index 8 sets its own. */
static char *exploration_arguments[] = {"run_exploration", "flashdb", "16x4096-prog1", "out.jsonl",
                                        "0x20261018",      "2",       "4096",          "on",
                                        "plan=7",          "preload", "settle"};

/* Copies the exploration arguments into `arguments`, which holds them, and returns their count. */
static int copy_exploration_arguments(char **arguments)
{
    const size_t count = sizeof(exploration_arguments) / sizeof(exploration_arguments[0]);
    for (size_t index = 0; index < count; ++index) {
        arguments[index] = exploration_arguments[index];
    }
    return (int)count;
}

/* The plan word is taken out, the words around it keep their order, and the count drops by one. */
static void test_take_plan_word_removes_the_word_and_keeps_the_other_words(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    bool given = false;
    struct scan_cli_plan_word plan = {false, 0U};

    TEST_ASSERT_TRUE(scan_cli_take_plan_word(8, &argument_count, arguments, &given, &plan));
    TEST_ASSERT_TRUE(given);
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(7U, plan.filler_put_count);
    TEST_ASSERT_EQUAL_INT(10, argument_count);
    TEST_ASSERT_EQUAL_STRING("preload", arguments[8]);
    TEST_ASSERT_EQUAL_STRING("settle", arguments[9]);
}

/* The word plan=none is taken out as an unreached plan. */
static void test_take_plan_word_takes_none_as_an_unreached_plan(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[8] = "plan=none";
    bool given = false;
    struct scan_cli_plan_word plan = {true, 9U};

    TEST_ASSERT_TRUE(scan_cli_take_plan_word(8, &argument_count, arguments, &given, &plan));
    TEST_ASSERT_TRUE(given);
    TEST_ASSERT_FALSE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(0U, plan.filler_put_count);
    TEST_ASSERT_EQUAL_INT(10, argument_count);
}

/* Without a plan word the arguments are left as they are, and no plan is given. */
static void test_take_plan_word_without_the_word_leaves_the_arguments(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[8] = "retry";
    bool given = true;
    struct scan_cli_plan_word plan = {false, 0U};

    TEST_ASSERT_TRUE(scan_cli_take_plan_word(8, &argument_count, arguments, &given, &plan));
    TEST_ASSERT_FALSE(given);
    TEST_ASSERT_EQUAL_INT(11, argument_count);
    TEST_ASSERT_EQUAL_STRING("retry", arguments[8]);
    TEST_ASSERT_EQUAL_STRING("settle", arguments[10]);
}

/* A plan word before index `first` is a positional argument, so it is not taken. */
static void test_take_plan_word_reads_only_the_words_from_the_first_index(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[3] = "plan=7";
    arguments[8] = "retry";
    bool given = true;
    struct scan_cli_plan_word plan = {false, 0U};

    TEST_ASSERT_TRUE(scan_cli_take_plan_word(8, &argument_count, arguments, &given, &plan));
    TEST_ASSERT_FALSE(given);
    TEST_ASSERT_EQUAL_INT(11, argument_count);
    TEST_ASSERT_EQUAL_STRING("plan=7", arguments[3]);
}

/* A second plan word is refused, and the arguments are left as they were. */
static void test_take_plan_word_refuses_a_second_plan_word(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[10] = "plan=none";
    bool given = true;
    struct scan_cli_plan_word plan = {true, 9U};

    TEST_ASSERT_FALSE(scan_cli_take_plan_word(8, &argument_count, arguments, &given, &plan));
    TEST_ASSERT_EQUAL_INT(11, argument_count);
    TEST_ASSERT_EQUAL_STRING("plan=7", arguments[8]);
    TEST_ASSERT_EQUAL_STRING("plan=none", arguments[10]);
    TEST_ASSERT_TRUE(given);
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(9U, plan.filler_put_count);
}

/* A malformed plan word is refused, and the arguments are left as they were. */
static void test_take_plan_word_refuses_a_malformed_word(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[8] = "plan=x";
    bool given = true;
    struct scan_cli_plan_word plan = {true, 9U};

    TEST_ASSERT_FALSE(scan_cli_take_plan_word(8, &argument_count, arguments, &given, &plan));
    TEST_ASSERT_EQUAL_INT(11, argument_count);
    TEST_ASSERT_EQUAL_STRING("plan=x", arguments[8]);
    TEST_ASSERT_TRUE(given);
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_UINT32(9U, plan.filler_put_count);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_take_plan_word_removes_the_word_and_keeps_the_other_words);
    RUN_TEST(test_take_plan_word_takes_none_as_an_unreached_plan);
    RUN_TEST(test_take_plan_word_without_the_word_leaves_the_arguments);
    RUN_TEST(test_take_plan_word_reads_only_the_words_from_the_first_index);
    RUN_TEST(test_take_plan_word_refuses_a_second_plan_word);
    RUN_TEST(test_take_plan_word_refuses_a_malformed_word);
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
