/* Statuses that no test returns: NO_MEMORY, when the choice sequence of a line cannot be allocated,
 * which the host allocator does not fail in these tests. */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <explore/record.h>
#include <scan/scan.h>
#include <unity.h>

#define LINE_BYTES 1024U

/* The explore_result line of LittleFS, workload seed 1, cut 33, value-change bound 2, 4096 runs
 * per case, with pruning and every workload flag and switch off. It holds 3 runs in 8 states,
 * none violating, and the choice sequence 2, 0. Each test changes one part of it. */
static const char base_line[] =
    "{\"schema_version\":2,\"record_type\":\"explore_result\",\"library\":\"littlefs\","
    "\"workload_seed\":1,\"cut_operation_index\":33,\"cut_kind\":\"program\",\"max_value_changes\":"
    "2,"
    "\"max_runs_per_case\":4096,\"state_pruning\":true,\"retry_interrupted_update\":false,"
    "\"preload_before_update\":false,\"choose_completed_units\":false,\"resident_keys\":false,"
    "\"preload_collection\":false,\"program_settles_unstable_bits\":false,\"max_mixed_bytes\":0,"
    "\"max_erase_deviations\":0,\"hold_reads_until_released\":false,\"run_count\":3,"
    "\"pruned_run_count\":1,\"state_count\":8,\"violating_run_count\":0,"
    "\"first_violation_run\":0,\"complete\":true,\"violation_rule\":null,"
    "\"details\":\"no explored run violated an oracle rule\",\"choice_sequence\":[2,0]}";

/* A preload line of LittleFS, workload seed 7, with the collection plan, the settle switch, both
 * bounds and the held reads on, pruning off, and an empty choice sequence. */
static const char collection_line[] =
    "{\"schema_version\":2,\"record_type\":\"explore_preload_result\",\"library\":\"littlefs\","
    "\"workload_seed\":7,\"cut_operation_index\":33,\"cut_kind\":\"program\",\"max_value_changes\":"
    "7,"
    "\"max_runs_per_case\":8,\"state_pruning\":false,\"retry_interrupted_update\":false,"
    "\"preload_before_update\":true,\"choose_completed_units\":false,\"resident_keys\":false,"
    "\"preload_collection\":true,\"program_settles_unstable_bits\":true,\"max_mixed_bytes\":3,"
    "\"max_erase_deviations\":2,\"hold_reads_until_released\":true,\"run_count\":1,"
    "\"pruned_run_count\":0,\"state_count\":1,\"violating_run_count\":0,"
    "\"first_violation_run\":0,\"complete\":true,\"violation_rule\":null,"
    "\"details\":\"no explored run violated an oracle rule\",\"choice_sequence\":[]}";

void setUp(void)
{
}

void tearDown(void)
{
}

/* Writes into `out` the text of `text` with the first occurrence of `from` replaced by `to`, and
 * checks that the length written is the length of the new text. */
static void replace_text(const char *text, const char *from, const char *to, char *out,
                         size_t out_size)
{
    const char *match = strstr(text, from);
    TEST_ASSERT_NOT_NULL(match);
    const size_t expected_length = strlen(text) - strlen(from) + strlen(to);
    const int written =
        snprintf(out, out_size, "%.*s%s%s", (int)(match - text), text, to, match + strlen(from));
    TEST_ASSERT_EQUAL_UINT64(expected_length, (uint64_t)written);
}

/* Reads the base line with one part replaced, and checks that the read is refused, that the
 * result keeps its initial values, and that it holds no allocation. */
static void expect_refused_replacement(const char *from, const char *to)
{
    char line[LINE_BYTES];
    struct explore_result_line fields = {0};
    replace_text(base_line, from, to, line, sizeof(line));

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_read_result_line(line, "littlefs", &fields));
    TEST_ASSERT_EQUAL_UINT64(0U, fields.workload_seed);
    TEST_ASSERT_NULL(fields.choices);
}

/* Reads the base line into `fields`, which the caller releases. */
static void read_base_line(struct explore_result_line *fields)
{
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_read_result_line(base_line, "littlefs", fields));
}

/* Reads the collection line into `fields`, which the caller releases. */
static void read_collection_line(struct explore_result_line *fields)
{
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_read_result_line(collection_line, "littlefs", fields));
}

static void test_result_line_reads_the_workload_and_cut(void)
{
    struct explore_result_line fields = {0};
    read_base_line(&fields);
    TEST_ASSERT_EQUAL_UINT64(1U, fields.workload_seed);
    TEST_ASSERT_EQUAL_UINT64(33U, fields.cut_operation_index);
    TEST_ASSERT_EQUAL_UINT64(3U, fields.run_count);
    explore_result_line_destroy(&fields);
}

static void test_result_line_reads_the_bounds_and_pruning(void)
{
    struct explore_result_line fields = {0};
    read_base_line(&fields);
    TEST_ASSERT_EQUAL_UINT32(2U, fields.limits.max_value_changes);
    TEST_ASSERT_EQUAL_UINT64(4096U, fields.limits.max_runs_per_case);
    TEST_ASSERT_TRUE(fields.limits.prune_states);
    explore_result_line_destroy(&fields);
}

static void test_result_line_reads_the_workload_flags_as_off(void)
{
    struct explore_result_line fields = {0};
    read_base_line(&fields);
    TEST_ASSERT_FALSE(fields.retry_interrupted_update);
    TEST_ASSERT_FALSE(fields.preload_before_update);
    TEST_ASSERT_FALSE(fields.choose_completed_units);
    explore_result_line_destroy(&fields);
}

static void test_result_line_reads_the_resident_and_collection_flags_as_off(void)
{
    struct explore_result_line fields = {0};
    read_base_line(&fields);
    TEST_ASSERT_FALSE(fields.resident_keys);
    TEST_ASSERT_FALSE(fields.preload_collection);
    explore_result_line_destroy(&fields);
}

static void test_result_line_reads_the_switches_as_off(void)
{
    struct explore_result_line fields = {0};
    read_base_line(&fields);
    TEST_ASSERT_FALSE(fields.limits.program_settles_unstable_bits);
    TEST_ASSERT_EQUAL_UINT32(0U, fields.limits.max_mixed_bytes);
    TEST_ASSERT_EQUAL_UINT32(0U, fields.limits.max_erase_deviations);
    TEST_ASSERT_FALSE(fields.limits.hold_reads_until_released);
    explore_result_line_destroy(&fields);
}

static void test_result_line_reads_the_choice_sequence(void)
{
    struct explore_result_line fields = {0};
    read_base_line(&fields);
    TEST_ASSERT_EQUAL_UINT64(2U, fields.choice_count);
    TEST_ASSERT_EQUAL_UINT32(2U, fields.choices[0]);
    TEST_ASSERT_EQUAL_UINT32(0U, fields.choices[1]);
    explore_result_line_destroy(&fields);
}

/* The preload and collection flags of a collection line are on, and resident keys are off. */
static void test_result_line_reads_the_collection_flags(void)
{
    struct explore_result_line fields = {0};
    read_collection_line(&fields);
    TEST_ASSERT_TRUE(fields.preload_before_update);
    TEST_ASSERT_TRUE(fields.preload_collection);
    TEST_ASSERT_FALSE(fields.resident_keys);
    explore_result_line_destroy(&fields);
}

static void test_result_line_reads_the_switches_of_a_collection_line(void)
{
    struct explore_result_line fields = {0};
    read_collection_line(&fields);
    TEST_ASSERT_TRUE(fields.limits.program_settles_unstable_bits);
    TEST_ASSERT_EQUAL_UINT32(3U, fields.limits.max_mixed_bytes);
    TEST_ASSERT_EQUAL_UINT32(2U, fields.limits.max_erase_deviations);
    TEST_ASSERT_TRUE(fields.limits.hold_reads_until_released);
    explore_result_line_destroy(&fields);
}

static void test_result_line_reads_the_seed_and_bounds_of_a_collection_line(void)
{
    struct explore_result_line fields = {0};
    read_collection_line(&fields);
    TEST_ASSERT_EQUAL_UINT64(7U, fields.workload_seed);
    TEST_ASSERT_EQUAL_UINT32(7U, fields.limits.max_value_changes);
    TEST_ASSERT_FALSE(fields.limits.prune_states);
    TEST_ASSERT_EQUAL_UINT64(0U, fields.choice_count);
    TEST_ASSERT_NULL(fields.choices);
    explore_result_line_destroy(&fields);
}

/* A preload line with resident keys reads the resident flag and no collection flag. */
static void test_result_line_reads_the_resident_flag(void)
{
    char line[LINE_BYTES];
    struct explore_result_line fields = {0};
    replace_text(base_line, "\"record_type\":\"explore_result\"",
                 "\"record_type\":\"explore_preload_result\"", line, sizeof(line));
    char with_preload[LINE_BYTES];
    replace_text(line, "\"preload_before_update\":false", "\"preload_before_update\":true",
                 with_preload, sizeof(with_preload));
    char with_resident[LINE_BYTES];
    replace_text(with_preload, "\"resident_keys\":false", "\"resident_keys\":true", with_resident,
                 sizeof(with_resident));

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_read_result_line(with_resident, "littlefs", &fields));
    TEST_ASSERT_TRUE(fields.preload_before_update);
    TEST_ASSERT_TRUE(fields.resident_keys);
    TEST_ASSERT_FALSE(fields.preload_collection);
    explore_result_line_destroy(&fields);
}

/* A line whose preload flag is set but whose record type is explore_result is refused, since the
 * record type must name the flags that the line sets. */
static void test_result_line_refuses_a_record_type_that_its_flags_do_not_name(void)
{
    expect_refused_replacement("\"preload_before_update\":false", "\"preload_before_update\":true");
}

static void test_result_line_refuses_schema_version_one(void)
{
    expect_refused_replacement("\"schema_version\":2", "\"schema_version\":1");
}

static void test_result_line_refuses_a_different_library(void)
{
    expect_refused_replacement("\"library\":\"littlefs\"", "\"library\":\"flashdb\"");
}

/* A line without one of its switch fields is refused, since the reader takes every field from it.
 */
static void test_result_line_refuses_a_missing_switch_field(void)
{
    expect_refused_replacement("\"hold_reads_until_released\":false,", "");
}

static void test_result_line_refuses_a_non_boolean_flag(void)
{
    expect_refused_replacement("\"resident_keys\":false", "\"resident_keys\":1");
}

static void test_result_line_refuses_a_value_above_32_bits(void)
{
    expect_refused_replacement("\"max_value_changes\":2", "\"max_value_changes\":4294967296");
}

static void test_result_line_refuses_a_choice_above_32_bits(void)
{
    expect_refused_replacement("\"choice_sequence\":[2,0]", "\"choice_sequence\":[4294967296]");
}

static void test_result_line_refuses_an_unterminated_choice_sequence(void)
{
    expect_refused_replacement("\"choice_sequence\":[2,0]", "\"choice_sequence\":[2,0");
}

static void test_result_line_refuses_a_run_count_one_past_the_largest(void)
{
    expect_refused_replacement("\"run_count\":3", "\"run_count\":18446744073709551616");
}

static void test_result_line_reads_the_largest_run_count(void)
{
    char line[LINE_BYTES];
    struct explore_result_line fields = {0};
    replace_text(base_line, "\"run_count\":3", "\"run_count\":18446744073709551615", line,
                 sizeof(line));

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_read_result_line(line, "littlefs", &fields));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(18446744073709551615), fields.run_count);
    explore_result_line_destroy(&fields);
}

/* A number followed by a character other than ',' or '}' is refused. */
static void test_result_line_refuses_digits_followed_by_another_character(void)
{
    expect_refused_replacement("\"cut_operation_index\":33,", "\"cut_operation_index\":33x,");
}

static void test_result_line_refuses_a_null_argument(void)
{
    struct explore_result_line fields = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_read_result_line(NULL, "littlefs", &fields));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_read_result_line(base_line, NULL, &fields));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_read_result_line(base_line, "littlefs", NULL));
}

static void test_result_line_reads_the_cut_kind_as_program(void)
{
    struct explore_result_line fields = {0};
    read_base_line(&fields);
    TEST_ASSERT_EQUAL_INT(EXPLORE_CUT_PROGRAM, fields.cut_kind);
    explore_result_line_destroy(&fields);
}

static void test_result_line_reads_the_cut_kind_as_erase(void)
{
    char line[LINE_BYTES];
    replace_text(base_line, "\"cut_kind\":\"program\"", "\"cut_kind\":\"erase\"", line,
                 sizeof(line));
    struct explore_result_line fields = {0};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_read_result_line(line, "littlefs", &fields));
    TEST_ASSERT_EQUAL_INT(EXPLORE_CUT_ERASE, fields.cut_kind);
    explore_result_line_destroy(&fields);
}

static void test_result_line_refuses_an_unknown_cut_kind(void)
{
    expect_refused_replacement("\"cut_kind\":\"program\"", "\"cut_kind\":\"other\"");
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_result_line_reads_the_workload_and_cut);
    RUN_TEST(test_result_line_reads_the_bounds_and_pruning);
    RUN_TEST(test_result_line_reads_the_cut_kind_as_program);
    RUN_TEST(test_result_line_reads_the_cut_kind_as_erase);
    RUN_TEST(test_result_line_refuses_an_unknown_cut_kind);
    RUN_TEST(test_result_line_reads_the_workload_flags_as_off);
    RUN_TEST(test_result_line_reads_the_resident_and_collection_flags_as_off);
    RUN_TEST(test_result_line_reads_the_switches_as_off);
    RUN_TEST(test_result_line_reads_the_choice_sequence);
    RUN_TEST(test_result_line_reads_the_collection_flags);
    RUN_TEST(test_result_line_reads_the_switches_of_a_collection_line);
    RUN_TEST(test_result_line_reads_the_seed_and_bounds_of_a_collection_line);
    RUN_TEST(test_result_line_reads_the_resident_flag);
    RUN_TEST(test_result_line_refuses_a_record_type_that_its_flags_do_not_name);
    RUN_TEST(test_result_line_refuses_schema_version_one);
    RUN_TEST(test_result_line_refuses_a_different_library);
    RUN_TEST(test_result_line_refuses_a_missing_switch_field);
    RUN_TEST(test_result_line_refuses_a_non_boolean_flag);
    RUN_TEST(test_result_line_refuses_a_value_above_32_bits);
    RUN_TEST(test_result_line_refuses_a_choice_above_32_bits);
    RUN_TEST(test_result_line_refuses_an_unterminated_choice_sequence);
    RUN_TEST(test_result_line_refuses_a_run_count_one_past_the_largest);
    RUN_TEST(test_result_line_reads_the_largest_run_count);
    RUN_TEST(test_result_line_refuses_digits_followed_by_another_character);
    RUN_TEST(test_result_line_refuses_a_null_argument);
    return UNITY_END();
}
