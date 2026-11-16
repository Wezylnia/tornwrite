/* Statuses that no test returns: NO_MEMORY and DEVICE_ERROR, which the campaign returns from
 * scan_list_program_targets and explore_case when a layer below fails, as the case tests describe,
 * and COUNTER_OVERFLOW from the record writer, a 64-bit counter overflow that no record reaches. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <explore/explore.h>
#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "stream_checks.h"

static const struct scan_config campaign_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Every program operation of the update gets exactly one explore_result record, and the summary
 * counts those records. */
static void test_campaign_writes_one_record_per_program_target(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {0U, 2U, true, false, 0U, 0U, false};
    struct explore_summary summary = {0};
    uint64_t *indices = NULL;
    size_t program_count = 0U;
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_list_program_targets(target, &campaign_config,
                                                                    &indices, &program_count));
    /* The update of this seed has three program operations, the cuts 33, 193 and 216. */
    TEST_ASSERT_EQUAL_UINT64(3U, program_count);
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, explore_run_campaign(target, &campaign_config, &limits, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(program_count, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(
        program_count, stream_count_lines_with_prefix(
                           stream, "{\"schema_version\":2,\"record_type\":\"explore_result\","));
    TEST_ASSERT_EQUAL_UINT64(program_count, stream_count_lines(stream));
    /* A cut of a 16-byte program unit leaves more than one deferred byte, so each tree has more
     * than two runs, and the limit of two runs stops each of the three cases: 3 * 2 = 6 runs, and
     * every record says the case is not complete. Two runs whose choices before the checkpoint
     * differ leave the deferred bytes in different states, so the second run of a case either
     * reaches a new state or continues the first, and pruning stops no run. */
    TEST_ASSERT_EQUAL_UINT64(6U, summary.run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.pruned_run_count);
    TEST_ASSERT_EQUAL_UINT64(3U, stream_count_lines_with_field(stream, "complete", "false"));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    free(indices);
}

static void test_campaign_rejects_null_arguments(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {0U, 2U, true, false, 0U, 0U, false};
    struct explore_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign(target, &campaign_config, &limits, NULL, &summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign(NULL, &campaign_config, &limits, stream, &summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign(target, &campaign_config, NULL, stream, &summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign(target, &campaign_config, &limits, stream, NULL));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* With one run per case, every case has one run, so the summary counts one run per program target.
 */
static void test_campaign_with_one_run_per_case_counts_one_run_per_target(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {0U, 1U, true, false, 0U, 0U, false};
    struct explore_summary summary = {0};
    uint64_t *indices = NULL;
    size_t program_count = 0U;
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_list_program_targets(target, &campaign_config,
                                                                    &indices, &program_count));
    /* The update of this seed has three program operations, the cuts 33, 193 and 216. */
    TEST_ASSERT_EQUAL_UINT64(3U, program_count);
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, explore_run_campaign(target, &campaign_config, &limits, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(program_count, summary.record_count);
    /* The limit of one run stops each of the three cases after its first run. */
    TEST_ASSERT_EQUAL_UINT64(3U, summary.run_count);
    TEST_ASSERT_EQUAL_UINT64(3U, stream_count_lines_with_field(stream, "complete", "false"));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    free(indices);
}

/* A campaign whose completed units are chosen writes its three records under explore_units_result.
 * The first run of each case replays no choice, so it completes 0 units and its interrupted unit
 * keeps its erased bits; it violates no rule, and the limit of one run stops each case. */
static void test_campaign_with_chosen_units_writes_units_records(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {0U, 1U, true, false, 0U, 0U, false};
    struct scan_config config = campaign_config;
    config.choose_completed_units = true;
    struct explore_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_run_campaign(target, &config, &limits, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(3U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(3U, summary.run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(
        3U, stream_count_lines_with_prefix(
                stream, "{\"schema_version\":2,\"record_type\":\"explore_units_result\","));
    TEST_ASSERT_EQUAL_UINT64(3U, stream_count_lines(stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A zero run limit is refused by the first case, and the campaign returns that status. */
static void test_campaign_refuses_a_zero_run_limit(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {0U, 0U, true, false, 0U, 0U, false};
    struct explore_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        explore_run_campaign(target, &campaign_config, &limits, stream, &summary));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A stream that cannot be written makes the campaign return the record writer's IO_ERROR. */
static void test_campaign_reports_a_write_error(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {0U, 2U, true, false, 0U, 0U, false};
    struct explore_summary summary = {0};
    FILE *stream = fopen("/dev/null", "r");
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_IO_ERROR, explore_run_campaign(target, &campaign_config,
                                                                     &limits, stream, &summary));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A campaign whose limits set the four switches writes them in each of its three records, with the
 * values of the limits: the settle switch on, the bounds 2 and 3, and the held reads on. */
static void test_campaign_records_state_the_switches_of_its_limits(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {0U, 1U, true, true, 2U, 3U, true};
    struct explore_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, explore_run_campaign(target, &campaign_config, &limits, stream, &summary));
    TEST_ASSERT_EQUAL_UINT64(3U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(
        3U, stream_count_lines_with_field(stream, "program_settles_unstable_bits", "true"));
    TEST_ASSERT_EQUAL_UINT64(3U, stream_count_lines_with_field(stream, "max_mixed_bytes", "2"));
    TEST_ASSERT_EQUAL_UINT64(3U,
                             stream_count_lines_with_field(stream, "max_erase_deviations", "3"));
    TEST_ASSERT_EQUAL_UINT64(
        3U, stream_count_lines_with_field(stream, "hold_reads_until_released", "true"));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static const struct scan_config preload_campaign_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
    .preload_before_update = true,
};

/* Returns true when the two streams hold the same bytes, reading both from their start. */
static bool streams_hold_the_same_bytes(FILE *first, FILE *second)
{
    char *first_text = stream_copy(first);
    char *second_text = stream_copy(second);
    const bool same = strcmp(first_text, second_text) == 0;
    free(first_text);
    free(second_text);
    return same;
}

/* A campaign given the plan that scan_plan_preload finds writes the same bytes as the campaign that
 * searches it, for the program cuts and for the erase cuts. Both campaigns write records, so the
 * comparison is not of two empty streams. */
static void test_campaign_with_the_searched_plan_writes_the_same_records(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {0U, 1U, true, false, 0U, 0U, false};
    struct scan_preload_plan plan = {false, 0U};
    struct explore_summary searched = {0};
    struct explore_summary given = {0};
    FILE *searched_stream = tmpfile();
    FILE *given_stream = tmpfile();
    TEST_ASSERT_NOT_NULL(searched_stream);
    TEST_ASSERT_NOT_NULL(given_stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(target, &preload_campaign_config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_run_campaign(target, &preload_campaign_config, &limits,
                                               searched_stream, &searched));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_run_campaign_with_plan(target, &preload_campaign_config, &plan,
                                                         &limits, given_stream, &given));
    /* The update after the plan has three program operations, and the campaign writes one record
     * for each of them, as explore_run_cuts does for the list of scan_list_program_targets_planned.
     */
    TEST_ASSERT_EQUAL_UINT64(3U, searched.record_count);
    TEST_ASSERT_EQUAL_UINT64(searched.record_count, given.record_count);
    TEST_ASSERT_TRUE(streams_hold_the_same_bytes(searched_stream, given_stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(searched_stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(given_stream));
}

/* The erase campaign given the searched plan writes the same bytes as the one that searches it. */
static void test_erase_campaign_with_the_searched_plan_writes_the_same_records(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {0U, 1U, true, false, 0U, 0U, false};
    struct scan_preload_plan plan = {false, 0U};
    struct explore_summary searched = {0};
    struct explore_summary given = {0};
    FILE *searched_stream = tmpfile();
    FILE *given_stream = tmpfile();
    TEST_ASSERT_NOT_NULL(searched_stream);
    TEST_ASSERT_NOT_NULL(given_stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(target, &preload_campaign_config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_run_erase_campaign(target, &preload_campaign_config, &limits,
                                                     searched_stream, &searched));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, explore_run_erase_campaign_with_plan(target, &preload_campaign_config,
                                                             &plan, &limits, given_stream, &given));
    /* The update after the plan erases one sector, and the erase campaign writes one record for
     * that erase, as explore_run_cuts does for the list of scan_list_erase_targets. */
    TEST_ASSERT_EQUAL_UINT64(1U, searched.record_count);
    TEST_ASSERT_EQUAL_UINT64(searched.record_count, given.record_count);
    TEST_ASSERT_TRUE(streams_hold_the_same_bytes(searched_stream, given_stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(searched_stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(given_stream));
}

/* A plan with another filler count changes the preload, so the campaign writes other records: the
 * plan given to a campaign decides its cuts. */
static void test_campaign_with_another_filler_count_writes_other_records(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {0U, 1U, true, false, 0U, 0U, false};
    struct scan_preload_plan plan = {false, 0U};
    struct explore_summary searched = {0};
    struct explore_summary other = {0};
    FILE *searched_stream = tmpfile();
    FILE *other_stream = tmpfile();
    TEST_ASSERT_NOT_NULL(searched_stream);
    TEST_ASSERT_NOT_NULL(other_stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(target, &preload_campaign_config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_run_campaign(target, &preload_campaign_config, &limits,
                                               searched_stream, &searched));
    plan.filler_put_count += 1U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_run_campaign_with_plan(target, &preload_campaign_config, &plan,
                                                         &limits, other_stream, &other));
    TEST_ASSERT_FALSE(streams_hold_the_same_bytes(searched_stream, other_stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(searched_stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(other_stream));
}

/* A plan that is not reached writes no records for either cut kind and sets the summary flag. */
static void test_campaign_with_an_unreached_plan_writes_no_records(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {0U, 1U, true, false, 0U, 0U, false};
    const struct scan_preload_plan unreached = {false, 0U};
    struct explore_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_run_campaign_with_plan(target, &preload_campaign_config,
                                                         &unreached, &limits, stream, &summary));
    TEST_ASSERT_TRUE(summary.preload_not_reached);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.run_count);
    expect_stream_text(stream, "");
    memset(&summary, 0, sizeof(summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_run_erase_campaign_with_plan(
                                              target, &preload_campaign_config, &unreached, &limits,
                                              stream, &summary));
    TEST_ASSERT_TRUE(summary.preload_not_reached);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* The plan-taking campaigns refuse a NULL plan, and the other NULL arguments as the searching ones
 * do. */
static void test_campaign_with_plan_rejects_null_arguments(void)
{
    const struct scan_target *target = littlefs_scan_target();
    const struct explore_limits limits = {0U, 1U, true, false, 0U, 0U, false};
    const struct scan_preload_plan plan = {true, 0U};
    struct explore_summary summary = {0};
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign_with_plan(target, &preload_campaign_config, NULL,
                                                         &limits, stream, &summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_erase_campaign_with_plan(target, &preload_campaign_config,
                                                               NULL, &limits, stream, &summary));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        explore_run_campaign_with_plan(target, NULL, &plan, &limits, stream, &summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign_with_plan(target, &preload_campaign_config, &plan,
                                                         &limits, NULL, &summary));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_campaign_with_the_searched_plan_writes_the_same_records);
    RUN_TEST(test_erase_campaign_with_the_searched_plan_writes_the_same_records);
    RUN_TEST(test_campaign_with_another_filler_count_writes_other_records);
    RUN_TEST(test_campaign_with_an_unreached_plan_writes_no_records);
    RUN_TEST(test_campaign_with_plan_rejects_null_arguments);
    RUN_TEST(test_campaign_records_state_the_switches_of_its_limits);
    RUN_TEST(test_campaign_writes_one_record_per_program_target);
    RUN_TEST(test_campaign_rejects_null_arguments);
    RUN_TEST(test_campaign_with_one_run_per_case_counts_one_run_per_target);
    RUN_TEST(test_campaign_with_chosen_units_writes_units_records);
    RUN_TEST(test_campaign_refuses_a_zero_run_limit);
    RUN_TEST(test_campaign_reports_a_write_error);
    return UNITY_END();
}
