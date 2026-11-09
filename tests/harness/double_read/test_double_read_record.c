/* Statuses that no test returns: NO_MEMORY from the record builder, an allocation failure in a host
 * module, and COUNTER_OVERFLOW, a 64-bit counter overflow that no record in the tests reaches. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <double_read/double_read.h>
#include <double_read/record.h>
#include <unity.h>

void setUp(void)
{
}

void tearDown(void)
{
}

static const uint32_t run_choices[3] = {1U, 2U, 0U};
static const uint64_t stack_offsets[2] = {4660U, 22136U};

static struct double_read_run littlefs_run(void)
{
    const struct double_read_run run = {.library = "littlefs",
                                        .workload_seed = 539365400U,
                                        .cut_operation_index = 33U,
                                        .max_value_changes = 1U,
                                        .retry_interrupted_update = false,
                                        .preload_before_update = false,
                                        .choose_completed_units = true,
                                        .choices = run_choices,
                                        .choice_count = 3U};
    return run;
}

static struct double_read_event read_again_event(void)
{
    const struct double_read_event event = {.operation_index = 40U,
                                            .byte_address = 497U,
                                            .previous_operation_index = 38U,
                                            .kind = DOUBLE_READ_READ_AGAIN_BY_ONE_INSTANCE,
                                            .instance = 2U,
                                            .previous_instance = 2U};
    return event;
}

static struct double_read_site program_site(void)
{
    const struct double_read_site site = {
        .kind = DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ,
        .stack = {stack_offsets, 2U},
        .event_count = 7U,
        .run_count = 3U,
        .first_run = 2U,
        .first_event = {.operation_index = 61U,
                        .byte_address = 500U,
                        .previous_operation_index = 0U,
                        .kind = DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ,
                        .instance = 2U,
                        .previous_instance = 0U}};
    return site;
}

static FILE *open_stream(void)
{
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("no temporary file for the record");
    }
    return stream;
}

static void expect_stream_text(FILE *stream, const char *expected)
{
    char actual[1024] = {0};

    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    const size_t read_count = fread(actual, 1U, sizeof(actual) - 1U, stream);
    TEST_ASSERT_EQUAL_UINT(strlen(expected), read_count);
    TEST_ASSERT_EQUAL_STRING(expected, actual);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_event_record_is_written_as_one_line_in_field_order(void)
{
    const struct double_read_run run = littlefs_run();
    const struct double_read_event event = read_again_event();
    const struct double_read_call_stack stack = {stack_offsets, 2U};
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_write_event(stream, &run, &event, &stack));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"double_read_event\",\"library\":\"littlefs\","
        "\"workload_seed\":539365400,\"cut_operation_index\":33,\"max_value_changes\":1,"
        "\"retry_interrupted_update\":false,\"preload_before_update\":false,"
        "\"choose_completed_units\":true,\"choice_sequence\":[1,2,0],"
        "\"event\":\"read_again_by_one_instance\",\"operation_index\":40,\"instance\":2,"
        "\"byte_address\":497,\"previous_operation_index\":38,\"previous_instance\":2,"
        "\"call_stack\":[4660,22136]}\n");
}

/* An event of the last kind, with no choices, no previous read, an empty call stack and a cut index
 * of 1. */
static void test_event_record_with_empty_sequences_and_a_cut_of_one(void)
{
    struct double_read_run run = littlefs_run();
    const struct double_read_event event = {.operation_index = 2U,
                                            .byte_address = 0U,
                                            .previous_operation_index = 0U,
                                            .kind = DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ,
                                            .instance = 1U,
                                            .previous_instance = 0U};
    const struct double_read_call_stack stack = {NULL, 0U};
    FILE *stream = open_stream();

    run.cut_operation_index = 1U;
    run.choices = NULL;
    run.choice_count = 0U;
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_write_event(stream, &run, &event, &stack));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"double_read_event\",\"library\":\"littlefs\","
        "\"workload_seed\":539365400,\"cut_operation_index\":1,\"max_value_changes\":1,"
        "\"retry_interrupted_update\":false,\"preload_before_update\":false,"
        "\"choose_completed_units\":true,\"choice_sequence\":[],"
        "\"event\":\"programmed_without_a_read\",\"operation_index\":2,\"instance\":1,"
        "\"byte_address\":0,\"previous_operation_index\":0,\"previous_instance\":0,"
        "\"call_stack\":[]}\n");
}

static void test_largest_values_are_written_in_full(void)
{
    static const uint32_t largest_choice[1] = {UINT32_MAX};
    static const uint64_t largest_offset[1] = {UINT64_MAX};
    const struct double_read_run run = {.library = "zms",
                                        .workload_seed = UINT64_MAX,
                                        .cut_operation_index = UINT64_MAX,
                                        .max_value_changes = UINT32_MAX,
                                        .retry_interrupted_update = true,
                                        .preload_before_update = true,
                                        .choose_completed_units = false,
                                        .choices = largest_choice,
                                        .choice_count = 1U};
    const struct double_read_event event = {.operation_index = UINT64_MAX,
                                            .byte_address = UINT64_MAX,
                                            .previous_operation_index = UINT64_MAX,
                                            .kind = DOUBLE_READ_READ_AGAIN_BY_A_LATER_INSTANCE,
                                            .instance = UINT32_MAX,
                                            .previous_instance = UINT32_MAX};
    const struct double_read_call_stack stack = {largest_offset, 1U};
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_write_event(stream, &run, &event, &stack));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"double_read_event\",\"library\":\"zms\","
        "\"workload_seed\":18446744073709551615,\"cut_operation_index\":18446744073709551615,"
        "\"max_value_changes\":4294967295,\"retry_interrupted_update\":true,"
        "\"preload_before_update\":true,\"choose_completed_units\":false,"
        "\"choice_sequence\":[4294967295],\"event\":\"read_again_by_a_later_instance\","
        "\"operation_index\":18446744073709551615,\"instance\":4294967295,"
        "\"byte_address\":18446744073709551615,\"previous_operation_index\":18446744073709551615,"
        "\"previous_instance\":4294967295,\"call_stack\":[18446744073709551615]}\n");
}

static void test_each_event_kind_has_its_record_name(void)
{
    TEST_ASSERT_EQUAL_STRING("read_again_by_one_instance",
                             double_read_event_name(DOUBLE_READ_READ_AGAIN_BY_ONE_INSTANCE));
    TEST_ASSERT_EQUAL_STRING("read_again_by_a_later_instance",
                             double_read_event_name(DOUBLE_READ_READ_AGAIN_BY_A_LATER_INSTANCE));
    TEST_ASSERT_EQUAL_STRING("programmed_while_unsettled",
                             double_read_event_name(DOUBLE_READ_PROGRAMMED_WHILE_UNSETTLED));
    TEST_ASSERT_EQUAL_STRING("programmed_without_a_read",
                             double_read_event_name(DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ));
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
    TEST_ASSERT_NULL(double_read_event_name((enum double_read_event_kind)4));
}

static void test_site_record_is_written_as_one_line_in_field_order(void)
{
    const struct double_read_run run = littlefs_run();
    const struct double_read_site site = program_site();
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK, double_read_write_site(stream, &run, &site));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"double_read_site\",\"library\":\"littlefs\","
        "\"workload_seed\":539365400,\"cut_operation_index\":33,\"max_value_changes\":1,"
        "\"retry_interrupted_update\":false,\"preload_before_update\":false,"
        "\"choose_completed_units\":true,\"event\":\"programmed_without_a_read\","
        "\"call_stack\":[4660,22136],\"event_count\":7,\"run_count\":3,\"first_run\":2,"
        "\"first_choice_sequence\":[1,2,0],\"first_operation_index\":61,"
        "\"first_instance\":2,\"first_byte_address\":500}\n");
}

/* The smallest counts of a site: one event in one run, the first. */
static void test_site_record_with_one_event_in_the_first_run(void)
{
    const struct double_read_run run = littlefs_run();
    struct double_read_site site = program_site();
    FILE *stream = open_stream();

    site.event_count = 1U;
    site.run_count = 1U;
    site.first_run = 1U;
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK, double_read_write_site(stream, &run, &site));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"double_read_site\",\"library\":\"littlefs\","
        "\"workload_seed\":539365400,\"cut_operation_index\":33,\"max_value_changes\":1,"
        "\"retry_interrupted_update\":false,\"preload_before_update\":false,"
        "\"choose_completed_units\":true,\"event\":\"programmed_without_a_read\","
        "\"call_stack\":[4660,22136],\"event_count\":1,\"run_count\":1,\"first_run\":1,"
        "\"first_choice_sequence\":[1,2,0],\"first_operation_index\":61,"
        "\"first_instance\":2,\"first_byte_address\":500}\n");
}

/* Writes an event with `run`, `event` and `stack`, expects INVALID_ARGUMENT, and checks that the
 * stream holds no byte. */
static void expect_invalid_event(const struct double_read_run *run,
                                 const struct double_read_event *event,
                                 const struct double_read_call_stack *stack)
{
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_write_event(stream, run, event, stack));
    expect_stream_text(stream, "");
}

static void test_invalid_event_records_write_no_bytes(void)
{
    const struct double_read_run valid_run = littlefs_run();
    const struct double_read_event valid_event = read_again_event();
    const struct double_read_call_stack valid_stack = {stack_offsets, 2U};
    const struct double_read_call_stack missing_offsets = {NULL, 1U};
    struct double_read_run run = valid_run;
    struct double_read_event event = valid_event;

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_write_event(NULL, &run, &event, &valid_stack));
    expect_invalid_event(NULL, &event, &valid_stack);
    expect_invalid_event(&run, NULL, &valid_stack);
    expect_invalid_event(&run, &event, NULL);
    expect_invalid_event(&run, &event, &missing_offsets);
    run.library = NULL;
    expect_invalid_event(&run, &event, &valid_stack);
    run = valid_run;
    run.cut_operation_index = 0U;
    expect_invalid_event(&run, &event, &valid_stack);
    run = valid_run;
    run.choices = NULL;
    expect_invalid_event(&run, &event, &valid_stack);
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
    event.kind = (enum double_read_event_kind)4;
    expect_invalid_event(&valid_run, &event, &valid_stack);
}

/* Writes `site` with the littlefs run, expects INVALID_ARGUMENT, and checks that the stream holds
 * no byte. */
static void expect_invalid_site(const struct double_read_site *site)
{
    const struct double_read_run run = littlefs_run();
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_write_site(stream, &run, site));
    expect_stream_text(stream, "");
}

static void test_invalid_site_records_write_no_bytes(void)
{
    const struct double_read_site valid = program_site();
    struct double_read_run run = littlefs_run();
    struct double_read_site site = valid;
    FILE *stream = open_stream();

    run.library = NULL;
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_write_site(stream, &run, &site));
    expect_stream_text(stream, "");
    expect_invalid_site(NULL);
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
    site.kind = (enum double_read_event_kind)4;
    expect_invalid_site(&site);
    site = valid;
    site.stack.offsets = NULL;
    expect_invalid_site(&site);
    site = valid;
    site.run_count = 0U;
    expect_invalid_site(&site);
    site = valid;
    site.first_run = 0U;
    expect_invalid_site(&site);
    site = valid;
    site.event_count = 2U;
    expect_invalid_site(&site);
    site = valid;
    site.first_event.kind = DOUBLE_READ_PROGRAMMED_WHILE_UNSETTLED;
    expect_invalid_site(&site);
}

/* A stream that cannot be written makes both writers return IO_ERROR. */
static const uint64_t run_result_sites[2] = {1U, 3U};

static void test_run_result_record_is_written_as_one_line_in_field_order(void)
{
    const struct double_read_run run = littlefs_run();
    const struct double_read_run_result result = {.run_number = 7U,
                                                  .pruned = false,
                                                  .violation_rule = "recovery_not_writable",
                                                  .site_numbers = run_result_sites,
                                                  .site_count = 2U};
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_write_run_result(stream, &run, &result));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"double_read_run_result\",\"library\":\"littlefs\","
        "\"workload_seed\":539365400,\"cut_operation_index\":33,\"max_value_changes\":1,"
        "\"retry_interrupted_update\":false,\"preload_before_update\":false,"
        "\"choose_completed_units\":true,\"run_number\":7,\"pruned\":false,"
        "\"violation_rule\":\"recovery_not_writable\",\"site_numbers\":[1,3]}\n");
}

/* A pruned run with no violation and no site, in a case with a cut of one. */
static void test_run_result_of_a_pruned_run_has_null_rule_and_empty_site_list(void)
{
    struct double_read_run run = littlefs_run();
    const struct double_read_run_result result = {.run_number = 1U,
                                                  .pruned = true,
                                                  .violation_rule = NULL,
                                                  .site_numbers = NULL,
                                                  .site_count = 0U};
    FILE *stream = open_stream();

    run.cut_operation_index = 1U;
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_write_run_result(stream, &run, &result));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"double_read_run_result\",\"library\":\"littlefs\","
        "\"workload_seed\":539365400,\"cut_operation_index\":1,\"max_value_changes\":1,"
        "\"retry_interrupted_update\":false,\"preload_before_update\":false,"
        "\"choose_completed_units\":true,\"run_number\":1,\"pruned\":true,"
        "\"violation_rule\":null,\"site_numbers\":[]}\n");
}

static void expect_invalid_run_result(const struct double_read_run *run,
                                      const struct double_read_run_result *result)
{
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_write_run_result(stream, run, result));
    expect_stream_text(stream, "");
}

/* A site number of 0, numbers out of order, a repeated number, a run number of 0 and a missing list
 * are refused, and nothing is written. */
static void test_invalid_run_result_records_write_no_bytes(void)
{
    static const uint64_t zero_site[2] = {0U, 3U};
    static const uint64_t unsorted_sites[2] = {3U, 1U};
    static const uint64_t repeated_sites[2] = {1U, 1U};
    const struct double_read_run valid_run = littlefs_run();
    const struct double_read_run_result valid_result = {.run_number = 2U,
                                                        .pruned = false,
                                                        .violation_rule = NULL,
                                                        .site_numbers = run_result_sites,
                                                        .site_count = 2U};
    struct double_read_run run = valid_run;
    struct double_read_run_result result = valid_result;

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_write_run_result(NULL, &run, &result));
    expect_invalid_run_result(NULL, &result);
    expect_invalid_run_result(&run, NULL);
    run.library = NULL;
    expect_invalid_run_result(&run, &result);
    run = valid_run;
    run.cut_operation_index = 0U;
    expect_invalid_run_result(&run, &result);
    result.run_number = 0U;
    expect_invalid_run_result(&valid_run, &result);
    result = valid_result;
    result.site_numbers = NULL;
    expect_invalid_run_result(&valid_run, &result);
    result.site_numbers = zero_site;
    expect_invalid_run_result(&valid_run, &result);
    result.site_numbers = unsorted_sites;
    expect_invalid_run_result(&valid_run, &result);
    result.site_numbers = repeated_sites;
    expect_invalid_run_result(&valid_run, &result);
    result = valid_result;
    result.pruned = true;
    result.violation_rule = "cut_partial_value";
    expect_invalid_run_result(&valid_run, &result);
}

/* The largest run number and site number, written in full, with the rule of a run that is not
 * pruned. */
static void test_largest_run_result_values_are_written_in_full(void)
{
    static const uint64_t largest_site[1] = {UINT64_MAX};
    const struct double_read_run run = littlefs_run();
    const struct double_read_run_result result = {.run_number = UINT64_MAX,
                                                  .pruned = false,
                                                  .violation_rule = "recovery_not_writable",
                                                  .site_numbers = largest_site,
                                                  .site_count = 1U};
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_write_run_result(stream, &run, &result));
    expect_stream_text(
        stream,
        "{\"schema_version\":1,\"record_type\":\"double_read_run_result\",\"library\":\"littlefs\","
        "\"workload_seed\":539365400,\"cut_operation_index\":33,\"max_value_changes\":1,"
        "\"retry_interrupted_update\":false,\"preload_before_update\":false,\"choose_completed_"
        "units\":true,"
        "\"run_number\":18446744073709551615,\"pruned\":false,"
        "\"violation_rule\":\"recovery_not_writable\",\"site_numbers\":[18446744073709551615]}\n");
}

static void test_read_only_stream_reports_io_error(void)
{
    const struct double_read_run run = littlefs_run();
    const struct double_read_event event = read_again_event();
    const struct double_read_call_stack stack = {stack_offsets, 2U};
    const struct double_read_site site = program_site();
    FILE *stream = fopen("/dev/null", "r");

    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_IO_ERROR,
                          double_read_write_event(stream, &run, &event, &stack));
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_IO_ERROR, double_read_write_site(stream, &run, &site));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_event_record_is_written_as_one_line_in_field_order);
    RUN_TEST(test_event_record_with_empty_sequences_and_a_cut_of_one);
    RUN_TEST(test_largest_values_are_written_in_full);
    RUN_TEST(test_each_event_kind_has_its_record_name);
    RUN_TEST(test_site_record_is_written_as_one_line_in_field_order);
    RUN_TEST(test_site_record_with_one_event_in_the_first_run);
    RUN_TEST(test_invalid_event_records_write_no_bytes);
    RUN_TEST(test_invalid_site_records_write_no_bytes);
    RUN_TEST(test_run_result_record_is_written_as_one_line_in_field_order);
    RUN_TEST(test_run_result_of_a_pruned_run_has_null_rule_and_empty_site_list);
    RUN_TEST(test_invalid_run_result_records_write_no_bytes);
    RUN_TEST(test_largest_run_result_values_are_written_in_full);
    RUN_TEST(test_read_only_stream_reports_io_error);
    return UNITY_END();
}
