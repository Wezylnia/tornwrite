#include <stdbool.h>
#include <stddef.h>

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

/* The arguments of an exploration: its eight positional arguments, then the words from index 8 on,
 * which hold the progress word progress=out.progress. A test that needs another word sets its own.
 */
static char *exploration_arguments[] = {"run_exploration",
                                        "flashdb",
                                        "16x4096-prog1",
                                        "out.jsonl",
                                        "0x20261018",
                                        "2",
                                        "4096",
                                        "on",
                                        "progress=out.progress",
                                        "preload",
                                        "settle"};

/* Copies the exploration arguments into `arguments`, which holds them, and returns their count. */
static int copy_exploration_arguments(char **arguments)
{
    const size_t count = sizeof(exploration_arguments) / sizeof(exploration_arguments[0]);
    for (size_t index = 0; index < count; ++index) {
        arguments[index] = exploration_arguments[index];
    }
    return (int)count;
}

/* The progress word is taken out, the words around it keep their order, the count drops by one, and
 * the path is the text after progress=. */
static void test_take_progress_word_removes_the_word_and_gives_its_path(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    const char *path = NULL;

    TEST_ASSERT_TRUE(scan_cli_take_progress_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_EQUAL_STRING("out.progress", path);
    TEST_ASSERT_EQUAL_INT(10, argument_count);
    TEST_ASSERT_EQUAL_STRING("preload", arguments[8]);
    TEST_ASSERT_EQUAL_STRING("settle", arguments[9]);
}

/* Everything after the first equals sign belongs to the path, so a path may hold equals signs. */
static void test_take_progress_word_keeps_equals_signs_in_the_path(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[8] = "progress=logs/cell=3.progress";
    const char *path = NULL;

    TEST_ASSERT_TRUE(scan_cli_take_progress_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_EQUAL_STRING("logs/cell=3.progress", path);
    TEST_ASSERT_EQUAL_INT(10, argument_count);
}

/* Without a progress word the arguments are left as they are, and the path is NULL. */
static void test_take_progress_word_without_the_word_leaves_the_arguments(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[8] = "retry";
    const char *path = "unset";

    TEST_ASSERT_TRUE(scan_cli_take_progress_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_NULL(path);
    TEST_ASSERT_EQUAL_INT(11, argument_count);
    TEST_ASSERT_EQUAL_STRING("retry", arguments[8]);
    TEST_ASSERT_EQUAL_STRING("settle", arguments[10]);
}

/* A progress word before index `first` is a positional argument, so it is not taken. */
static void test_take_progress_word_reads_only_the_words_from_the_first_index(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[3] = "progress=early.progress";
    arguments[8] = "retry";
    const char *path = "unset";

    TEST_ASSERT_TRUE(scan_cli_take_progress_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_NULL(path);
    TEST_ASSERT_EQUAL_INT(11, argument_count);
    TEST_ASSERT_EQUAL_STRING("progress=early.progress", arguments[3]);
}

/* A word that starts with the letters of the prefix but has no equals sign is another word, so it
 * stays among the arguments for the word parser to judge. */
static void test_take_progress_word_leaves_a_word_without_the_equals_sign(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[8] = "progress";
    const char *path = "unset";

    TEST_ASSERT_TRUE(scan_cli_take_progress_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_NULL(path);
    TEST_ASSERT_EQUAL_INT(11, argument_count);
    TEST_ASSERT_EQUAL_STRING("progress", arguments[8]);
}

/* A second progress word is refused, and the arguments and the path are left as they were. */
static void test_take_progress_word_refuses_a_second_progress_word(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[10] = "progress=other.progress";
    const char *path = "unset";

    TEST_ASSERT_FALSE(scan_cli_take_progress_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_EQUAL_INT(11, argument_count);
    TEST_ASSERT_EQUAL_STRING("progress=out.progress", arguments[8]);
    TEST_ASSERT_EQUAL_STRING("progress=other.progress", arguments[10]);
    TEST_ASSERT_EQUAL_STRING("unset", path);
}

/* The word progress= with no path is refused, and the arguments and the path are left as they were.
 */
static void test_take_progress_word_refuses_an_empty_path(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[8] = "progress=";
    const char *path = "unset";

    TEST_ASSERT_FALSE(scan_cli_take_progress_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_EQUAL_INT(11, argument_count);
    TEST_ASSERT_EQUAL_STRING("progress=", arguments[8]);
    TEST_ASSERT_EQUAL_STRING("unset", path);
}

/* With no argument at or after `first`, there is no word and nothing changes. */
static void test_take_progress_word_with_no_words_gives_no_path(void)
{
    char *arguments[11];
    (void)copy_exploration_arguments(arguments);
    int argument_count = 8;
    const char *path = "unset";

    TEST_ASSERT_TRUE(scan_cli_take_progress_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_NULL(path);
    TEST_ASSERT_EQUAL_INT(8, argument_count);
}

/* The status word is taken out like the progress word, and a progress word beside it stays. */
static void test_take_status_word_removes_the_word_and_leaves_the_progress_word(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[9] = "status=out.status";
    const char *path = NULL;

    TEST_ASSERT_TRUE(scan_cli_take_status_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_EQUAL_STRING("out.status", path);
    TEST_ASSERT_EQUAL_INT(10, argument_count);
    TEST_ASSERT_EQUAL_STRING("progress=out.progress", arguments[8]);
    TEST_ASSERT_EQUAL_STRING("settle", arguments[9]);
}

/* The progress word is taken out and a status word beside it stays. */
static void test_take_progress_word_leaves_the_status_word(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[9] = "status=out.status";
    const char *path = NULL;

    TEST_ASSERT_TRUE(scan_cli_take_progress_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_EQUAL_STRING("out.progress", path);
    TEST_ASSERT_EQUAL_INT(10, argument_count);
    TEST_ASSERT_EQUAL_STRING("status=out.status", arguments[8]);
    TEST_ASSERT_EQUAL_STRING("settle", arguments[9]);
}

/* Without a status word the arguments are left as they are, and the path is NULL. */
static void test_take_status_word_without_the_word_leaves_the_arguments(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    const char *path = "unset";

    TEST_ASSERT_TRUE(scan_cli_take_status_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_NULL(path);
    TEST_ASSERT_EQUAL_INT(11, argument_count);
    TEST_ASSERT_EQUAL_STRING("progress=out.progress", arguments[8]);
    TEST_ASSERT_EQUAL_STRING("settle", arguments[10]);
}

/* A status word before index `first` is a positional argument, so it is not taken. */
static void test_take_status_word_reads_only_the_words_from_the_first_index(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[3] = "status=early.status";
    const char *path = "unset";

    TEST_ASSERT_TRUE(scan_cli_take_status_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_NULL(path);
    TEST_ASSERT_EQUAL_INT(11, argument_count);
    TEST_ASSERT_EQUAL_STRING("status=early.status", arguments[3]);
}

/* A second status word is refused, and the arguments and the path are left as they were. */
static void test_take_status_word_refuses_a_second_status_word(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[9] = "status=a.status";
    arguments[10] = "status=b.status";
    const char *path = "unset";

    TEST_ASSERT_FALSE(scan_cli_take_status_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_EQUAL_INT(11, argument_count);
    TEST_ASSERT_EQUAL_STRING("status=a.status", arguments[9]);
    TEST_ASSERT_EQUAL_STRING("status=b.status", arguments[10]);
    TEST_ASSERT_EQUAL_STRING("unset", path);
}

/* The word status= with no path is refused, and the arguments and the path are left as they were.
 */
static void test_take_status_word_refuses_an_empty_path(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[9] = "status=";
    const char *path = "unset";

    TEST_ASSERT_FALSE(scan_cli_take_status_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_EQUAL_INT(11, argument_count);
    TEST_ASSERT_EQUAL_STRING("status=", arguments[9]);
    TEST_ASSERT_EQUAL_STRING("unset", path);
}

/* Everything after the first equals sign belongs to the path, as for the progress word. */
static void test_take_status_word_keeps_equals_signs_in_the_path(void)
{
    char *arguments[11];
    int argument_count = copy_exploration_arguments(arguments);
    arguments[9] = "status=logs/cell=3.status";
    const char *path = NULL;

    TEST_ASSERT_TRUE(scan_cli_take_status_word(8, &argument_count, arguments, &path));
    TEST_ASSERT_EQUAL_STRING("logs/cell=3.status", path);
    TEST_ASSERT_EQUAL_INT(10, argument_count);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_take_progress_word_removes_the_word_and_gives_its_path);
    RUN_TEST(test_take_progress_word_keeps_equals_signs_in_the_path);
    RUN_TEST(test_take_progress_word_without_the_word_leaves_the_arguments);
    RUN_TEST(test_take_progress_word_reads_only_the_words_from_the_first_index);
    RUN_TEST(test_take_progress_word_leaves_a_word_without_the_equals_sign);
    RUN_TEST(test_take_progress_word_refuses_a_second_progress_word);
    RUN_TEST(test_take_progress_word_refuses_an_empty_path);
    RUN_TEST(test_take_progress_word_with_no_words_gives_no_path);
    RUN_TEST(test_take_status_word_removes_the_word_and_leaves_the_progress_word);
    RUN_TEST(test_take_progress_word_leaves_the_status_word);
    RUN_TEST(test_take_status_word_without_the_word_leaves_the_arguments);
    RUN_TEST(test_take_status_word_reads_only_the_words_from_the_first_index);
    RUN_TEST(test_take_status_word_refuses_a_second_status_word);
    RUN_TEST(test_take_status_word_refuses_an_empty_path);
    RUN_TEST(test_take_status_word_keeps_equals_signs_in_the_path);
    return UNITY_END();
}
