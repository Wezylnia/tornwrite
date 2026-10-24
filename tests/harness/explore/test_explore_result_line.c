/* The reader returns OK and INVALID_ARGUMENT, and the tests below return each of them. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <explore/record.h>
#include <scan/scan.h>
#include <unity.h>

/* An explore_result line of LittleFS, with workload seed 1 and cut 33, up to its run count. */
#define LINE_START                                                                                 \
    "{\"schema_version\":1,\"record_type\":\"explore_result\","                                    \
    "\"library\":\"littlefs\",\"workload_seed\":1,\"cut_operation_index\":33,"

/* The fields between the cut index and the run count, and the fields after the run count. */
#define LINE_MIDDLE                                                                                \
    "\"max_value_changes\":2,\"max_runs_per_case\":4096,\"state_pruning\":true,"                   \
    "\"run_count\":"
#define LINE_END                                                                                   \
    ",\"pruned_run_count\":0,\"state_count\":20,\"violating_run_count\":0,"                        \
    "\"first_violation_run\":0,\"complete\":true,\"violation_rule\":null,"                         \
    "\"details\":\"no explored run violated an oracle rule\",\"choice_sequence\":[]}"

void setUp(void)
{
}

void tearDown(void)
{
}

/* Reads the line of LittleFS, seed 1, whose run count is `run_count_text`. */
static enum scan_status read_run_count(const char *run_count_text,
                                       struct explore_result_line *fields)
{
    char line[512];
    (void)snprintf(line, sizeof(line), LINE_START LINE_MIDDLE "%s" LINE_END, run_count_text);
    return explore_read_result_line(line, "littlefs", 1U, false, false, fields);
}

/* Reads a short line of LittleFS, seed 1, cut 33 and run count 20, with the given record type. */
static enum scan_status read_record_type(const char *record_type, bool retry, bool preload)
{
    char line[256];
    (void)snprintf(line, sizeof(line),
                   "{\"schema_version\":1,\"record_type\":\"%s\",\"library\":\"littlefs\","
                   "\"workload_seed\":1,\"cut_operation_index\":33,\"run_count\":20}",
                   record_type);
    struct explore_result_line fields = {0U, 0U};
    return explore_read_result_line(line, "littlefs", 1U, retry, preload, &fields);
}

static void test_result_line_reads_the_cut_and_run_count_of_a_matching_line(void)
{
    struct explore_result_line fields = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_read_result_line(LINE_START LINE_MIDDLE "20" LINE_END, "littlefs",
                                                   1U, false, false, &fields));
    TEST_ASSERT_EQUAL_UINT64(33U, fields.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT64(20U, fields.run_count);
}

static void test_result_line_reads_a_run_count_of_zero(void)
{
    struct explore_result_line fields = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, read_run_count("0", &fields));
    TEST_ASSERT_EQUAL_UINT64(0U, fields.run_count);
}

static void test_result_line_reads_the_largest_run_count(void)
{
    struct explore_result_line fields = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, read_run_count("18446744073709551615", &fields));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(18446744073709551615), fields.run_count);
}

static void test_result_line_refuses_a_run_count_one_past_the_largest(void)
{
    struct explore_result_line fields = {77U, 88U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          read_run_count("18446744073709551616", &fields));
    TEST_ASSERT_EQUAL_UINT64(77U, fields.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT64(88U, fields.run_count);
}

static void test_result_line_refuses_a_run_count_without_digits(void)
{
    struct explore_result_line fields = {77U, 88U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, read_run_count("null", &fields));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, read_run_count("-1", &fields));
    TEST_ASSERT_EQUAL_UINT64(88U, fields.run_count);
}

static void test_result_line_refuses_digits_followed_by_another_character(void)
{
    struct explore_result_line fields = {77U, 88U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, read_run_count("20x", &fields));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, read_run_count("20.0", &fields));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, read_run_count("20 ", &fields));
    TEST_ASSERT_EQUAL_UINT64(88U, fields.run_count);
}

static void test_result_line_accepts_a_closing_brace_after_the_digits(void)
{
    struct explore_result_line fields = {0U, 0U};
    const char *line =
        "{\"schema_version\":1,\"record_type\":\"explore_result\",\"library\":\"littlefs\","
        "\"workload_seed\":1,\"cut_operation_index\":33,\"run_count\":20}";

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_read_result_line(line, "littlefs", 1U, false, false, &fields));
    TEST_ASSERT_EQUAL_UINT64(33U, fields.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT64(20U, fields.run_count);
}

static void test_result_line_refuses_an_absent_field(void)
{
    struct explore_result_line fields = {77U, 88U};
    const char *without_run_count =
        "{\"schema_version\":1,\"record_type\":\"explore_result\",\"library\":\"littlefs\","
        "\"workload_seed\":1,\"cut_operation_index\":33,\"max_runs_per_case\":4096}";
    const char *without_cut =
        "{\"schema_version\":1,\"record_type\":\"explore_result\",\"library\":\"littlefs\","
        "\"workload_seed\":1,\"run_count\":20}";

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        explore_read_result_line(without_run_count, "littlefs", 1U, false, false, &fields));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        explore_read_result_line(without_cut, "littlefs", 1U, false, false, &fields));
    TEST_ASSERT_EQUAL_UINT64(77U, fields.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT64(88U, fields.run_count);
}

/* A library name that differs, or that is a prefix of the line's, is refused, and the outputs keep
 * their values; the same line with its own library is read. */
static void test_result_line_refuses_a_different_library(void)
{
    struct explore_result_line fields = {77U, 88U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_read_result_line(LINE_START LINE_MIDDLE "20" LINE_END, "flashdb",
                                                   1U, false, false, &fields));
    TEST_ASSERT_EQUAL_UINT64(77U, fields.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT64(88U, fields.run_count);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_read_result_line(LINE_START LINE_MIDDLE "20" LINE_END, "littlef",
                                                   1U, false, false, &fields));
    TEST_ASSERT_EQUAL_UINT64(77U, fields.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT64(88U, fields.run_count);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_read_result_line(LINE_START LINE_MIDDLE "20" LINE_END, "littlefs",
                                                   1U, false, false, &fields));
    TEST_ASSERT_EQUAL_UINT64(33U, fields.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT64(20U, fields.run_count);
}

/* A workload seed that differs is refused, and the outputs keep their values; the line's own seed
 * is read. */
static void test_result_line_refuses_a_different_workload_seed(void)
{
    struct explore_result_line fields = {77U, 88U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_read_result_line(LINE_START LINE_MIDDLE "20" LINE_END, "littlefs",
                                                   2U, false, false, &fields));
    TEST_ASSERT_EQUAL_UINT64(77U, fields.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT64(88U, fields.run_count);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_read_result_line(LINE_START LINE_MIDDLE "20" LINE_END, "littlefs",
                                                   1U, false, false, &fields));
    TEST_ASSERT_EQUAL_UINT64(33U, fields.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT64(20U, fields.run_count);
}

static void test_result_line_accepts_only_the_record_type_of_its_options(void)
{
    struct record_type_case {
        const char *record_type;
        bool retry;
        bool preload;
        enum scan_status status;
    };
    static const struct record_type_case cases[] = {
        {"explore_result", false, false, SCAN_STATUS_OK},
        {"explore_result", true, false, SCAN_STATUS_INVALID_ARGUMENT},
        {"explore_result", false, true, SCAN_STATUS_INVALID_ARGUMENT},
        {"explore_result", true, true, SCAN_STATUS_INVALID_ARGUMENT},
        {"explore_retry_result", false, false, SCAN_STATUS_INVALID_ARGUMENT},
        {"explore_retry_result", true, false, SCAN_STATUS_OK},
        {"explore_retry_result", false, true, SCAN_STATUS_INVALID_ARGUMENT},
        {"explore_retry_result", true, true, SCAN_STATUS_INVALID_ARGUMENT},
        {"explore_preload_result", false, false, SCAN_STATUS_INVALID_ARGUMENT},
        {"explore_preload_result", true, false, SCAN_STATUS_INVALID_ARGUMENT},
        {"explore_preload_result", false, true, SCAN_STATUS_OK},
        {"explore_preload_result", true, true, SCAN_STATUS_INVALID_ARGUMENT},
        {"explore_preload_retry_result", false, false, SCAN_STATUS_INVALID_ARGUMENT},
        {"explore_preload_retry_result", true, false, SCAN_STATUS_INVALID_ARGUMENT},
        {"explore_preload_retry_result", false, true, SCAN_STATUS_INVALID_ARGUMENT},
        {"explore_preload_retry_result", true, true, SCAN_STATUS_OK},
    };
    for (size_t index = 0U; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            cases[index].status,
            read_record_type(cases[index].record_type, cases[index].retry, cases[index].preload),
            cases[index].record_type);
    }
}

/* A NULL line, library or output is refused; with an output, it keeps its values. */
static void test_result_line_refuses_a_null_argument(void)
{
    struct explore_result_line fields = {77U, 88U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_read_result_line(NULL, "littlefs", 1U, false, false, &fields));
    TEST_ASSERT_EQUAL_UINT64(77U, fields.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT64(88U, fields.run_count);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_read_result_line(LINE_START LINE_MIDDLE "20" LINE_END, NULL, 1U,
                                                   false, false, &fields));
    TEST_ASSERT_EQUAL_UINT64(77U, fields.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT64(88U, fields.run_count);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_read_result_line(LINE_START LINE_MIDDLE "20" LINE_END, "littlefs",
                                                   1U, false, false, NULL));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_result_line_reads_the_cut_and_run_count_of_a_matching_line);
    RUN_TEST(test_result_line_reads_a_run_count_of_zero);
    RUN_TEST(test_result_line_reads_the_largest_run_count);
    RUN_TEST(test_result_line_refuses_a_run_count_one_past_the_largest);
    RUN_TEST(test_result_line_refuses_a_run_count_without_digits);
    RUN_TEST(test_result_line_refuses_digits_followed_by_another_character);
    RUN_TEST(test_result_line_accepts_a_closing_brace_after_the_digits);
    RUN_TEST(test_result_line_refuses_an_absent_field);
    RUN_TEST(test_result_line_refuses_a_different_library);
    RUN_TEST(test_result_line_refuses_a_different_workload_seed);
    RUN_TEST(test_result_line_accepts_only_the_record_type_of_its_options);
    RUN_TEST(test_result_line_refuses_a_null_argument);
    return UNITY_END();
}
