/* The progress report and the flush of a campaign.
 *
 * A campaign that is given a progress stream writes one line to it after every `interval_runs`-th
 * run of a case and one when each case ends, and it writes each case record to its stream when the
 * case ends. The campaign here is the littlefs update of seed 0x20261018 that explore_campaign
 * tests describe: three program operations (the cuts 33, 193 and 216) that a limit of two runs per
 * case stops, so each case makes the runs 1 and 2. The erase campaign is the preload update, whose
 * one erase operation is the cut 105 that scan_list_erase_targets lists for it.
 *
 * Statuses that no test returns: NO_MEMORY and DEVICE_ERROR, which the campaign returns when a
 * layer below fails, as the case tests describe. */

/* NOLINTNEXTLINE(*-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,*-identifier-naming) */
#define _POSIX_C_SOURCE 200809L

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <explore/explore.h>
#include <littlefs_kv/scan_target.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unity.h>

#include "stream_checks.h"

static const struct scan_config program_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

static const struct scan_config erase_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
    .preload_before_update = true,
};

static const struct explore_limits two_runs = {0U, 2U, true, false, 0U, 0U, false};
static const struct explore_limits one_run = {0U, 1U, true, false, 0U, 0U, false};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Runs the program campaign with the progress interval `interval_runs` into a fresh progress stream
 * and returns the stream, positioned anywhere. The records go to `records`. */
static FILE *run_program_campaign_reporting(uint64_t interval_runs, FILE *records)
{
    FILE *progress_stream = tmpfile();
    TEST_ASSERT_NOT_NULL(progress_stream);
    const struct explore_progress progress = {.stream = progress_stream,
                                              .interval_runs = interval_runs};
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_run_campaign_with_progress(
                                              littlefs_scan_target(), &program_config, NULL,
                                              &two_runs, false, &progress, records, &summary));
    TEST_ASSERT_EQUAL_UINT64(3U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(6U, summary.run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violating_run_count);
    return progress_stream;
}

/* An interval of one reports each run, and each case end follows the last run of its case. */
static void test_progress_at_interval_one_reports_every_run_and_each_case_end(void)
{
    FILE *records = tmpfile();
    TEST_ASSERT_NOT_NULL(records);
    FILE *progress = run_program_campaign_reporting(1U, records);

    expect_stream_text(progress, "case=1 cases=3 cut=33 runs=1 violating_runs=0 ended=0\n"
                                 "case=1 cases=3 cut=33 runs=2 violating_runs=0 ended=0\n"
                                 "case=1 cases=3 cut=33 runs=2 violating_runs=0 ended=1\n"
                                 "case=2 cases=3 cut=193 runs=1 violating_runs=0 ended=0\n"
                                 "case=2 cases=3 cut=193 runs=2 violating_runs=0 ended=0\n"
                                 "case=2 cases=3 cut=193 runs=2 violating_runs=0 ended=1\n"
                                 "case=3 cases=3 cut=216 runs=1 violating_runs=0 ended=0\n"
                                 "case=3 cases=3 cut=216 runs=2 violating_runs=0 ended=0\n"
                                 "case=3 cases=3 cut=216 runs=2 violating_runs=0 ended=1\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(progress));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
}

/* An interval of two reports the runs whose number is a multiple of two: the second run of each
 * case, which is also its last. */
static void test_progress_at_interval_two_reports_the_second_run_and_each_case_end(void)
{
    FILE *records = tmpfile();
    TEST_ASSERT_NOT_NULL(records);
    FILE *progress = run_program_campaign_reporting(2U, records);

    expect_stream_text(progress, "case=1 cases=3 cut=33 runs=2 violating_runs=0 ended=0\n"
                                 "case=1 cases=3 cut=33 runs=2 violating_runs=0 ended=1\n"
                                 "case=2 cases=3 cut=193 runs=2 violating_runs=0 ended=0\n"
                                 "case=2 cases=3 cut=193 runs=2 violating_runs=0 ended=1\n"
                                 "case=3 cases=3 cut=216 runs=2 violating_runs=0 ended=0\n"
                                 "case=3 cases=3 cut=216 runs=2 violating_runs=0 ended=1\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(progress));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
}

/* The largest interval, which no case reaches, leaves only the case end lines. */
static void test_progress_at_the_largest_interval_reports_only_the_case_ends(void)
{
    FILE *records = tmpfile();
    TEST_ASSERT_NOT_NULL(records);
    FILE *progress = run_program_campaign_reporting(UINT64_MAX, records);

    expect_stream_text(progress, "case=1 cases=3 cut=33 runs=2 violating_runs=0 ended=1\n"
                                 "case=2 cases=3 cut=193 runs=2 violating_runs=0 ended=1\n"
                                 "case=3 cases=3 cut=216 runs=2 violating_runs=0 ended=1\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(progress));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
}

/* The erase campaign reports the cut of its erase operation and its one case. */
static void test_erase_campaign_progress_names_the_erase_cut_and_the_case_count(void)
{
    FILE *records = tmpfile();
    FILE *progress_stream = tmpfile();
    TEST_ASSERT_NOT_NULL(records);
    TEST_ASSERT_NOT_NULL(progress_stream);
    const struct explore_progress progress = {.stream = progress_stream, .interval_runs = 1U};
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_run_campaign_with_progress(
                                              littlefs_scan_target(), &erase_config, NULL, &one_run,
                                              true, &progress, records, &summary));
    TEST_ASSERT_EQUAL_UINT64(1U, summary.record_count);
    expect_stream_text(progress_stream, "case=1 cases=1 cut=105 runs=1 violating_runs=0 ended=0\n"
                                        "case=1 cases=1 cut=105 runs=1 violating_runs=0 ended=1\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(progress_stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
}

/* A plan that the caller gives is the campaign's plan, and the progress follows it. The plan of
 * three filler puts places the program operations of the update at the cuts 642, 644, 688 and 701,
 * which scan_list_program_targets_planned lists for that plan; the plan that the campaign searches
 * for places them elsewhere. A plan that is not reached leaves a campaign with no case and no line.
 */
static void test_progress_with_a_given_plan_reports_the_cuts_after_that_plan(void)
{
    const struct scan_preload_plan three_fillers = {true, 3U};
    const struct scan_preload_plan not_reached = {false, 0U};
    FILE *records = tmpfile();
    FILE *progress_stream = tmpfile();
    TEST_ASSERT_NOT_NULL(records);
    TEST_ASSERT_NOT_NULL(progress_stream);
    const struct explore_progress progress = {.stream = progress_stream,
                                              .interval_runs = UINT64_MAX};
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_run_campaign_with_progress(
                                              littlefs_scan_target(), &erase_config, &three_fillers,
                                              &one_run, false, &progress, records, &summary));
    TEST_ASSERT_EQUAL_UINT64(4U, summary.record_count);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_run_campaign_with_progress(
                                              littlefs_scan_target(), &erase_config, &not_reached,
                                              &one_run, false, &progress, records, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    TEST_ASSERT_TRUE(summary.preload_not_reached);
    expect_stream_text(progress_stream, "case=1 cases=4 cut=642 runs=1 violating_runs=0 ended=1\n"
                                        "case=2 cases=4 cut=644 runs=1 violating_runs=0 ended=1\n"
                                        "case=3 cases=4 cut=688 runs=1 violating_runs=0 ended=1\n"
                                        "case=4 cases=4 cut=701 runs=1 violating_runs=0 ended=1\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(progress_stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
}

/* The records with a progress stream are the bytes of the records without one. */
static void test_records_with_progress_are_the_records_without_progress(void)
{
    FILE *plain_records = tmpfile();
    FILE *reported_records = tmpfile();
    TEST_ASSERT_NOT_NULL(plain_records);
    TEST_ASSERT_NOT_NULL(reported_records);
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_run_campaign(littlefs_scan_target(), &program_config, &two_runs,
                                               plain_records, &summary));
    FILE *progress = run_program_campaign_reporting(1U, reported_records);
    char *plain_text = stream_copy(plain_records);
    char *reported_text = stream_copy(reported_records);

    TEST_ASSERT_EQUAL_UINT64(3U, summary.record_count);
    TEST_ASSERT_EQUAL_STRING(plain_text, reported_text);
    free(plain_text);
    free(reported_text);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(progress));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(plain_records));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(reported_records));
}

/* Returns the length of the first record that the program campaign writes. */
static size_t first_record_length(void)
{
    FILE *records = tmpfile();
    struct explore_summary summary = {0};
    TEST_ASSERT_NOT_NULL(records);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_run_campaign(littlefs_scan_target(), &program_config, &two_runs,
                                               records, &summary));
    char *text = stream_copy(records);
    const size_t length = stream_line_length(text);
    free(text);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
    return length;
}

/* A campaign writes each case record to its stream when the case ends. The stream buffers more than
 * the records, and the progress stream refuses its first line, which comes after the first record,
 * so the campaign stops with that record and nothing else written: the file holds exactly the
 * first record when the call returns, before any flush or close by the caller. */
static void test_each_record_reaches_the_file_when_its_case_ends(void)
{
    FILE *records = tmpfile();
    FILE *refused = fopen("/dev/null", "r");
    TEST_ASSERT_NOT_NULL(records);
    TEST_ASSERT_NOT_NULL(refused);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, setvbuf(records, NULL, _IOFBF, 1U << 20));
    const struct explore_progress progress = {.stream = refused, .interval_runs = UINT64_MAX};
    struct explore_summary summary = {0};
    struct stat file_status;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_IO_ERROR,
                          explore_run_campaign_with_progress(littlefs_scan_target(),
                                                             &program_config, NULL, &two_runs,
                                                             false, &progress, records, &summary));
    TEST_ASSERT_EQUAL_INT(0, fstat(fileno(records), &file_status));
    TEST_ASSERT_EQUAL_UINT64(first_record_length(), (uint64_t)file_status.st_size);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(refused));
}

/* A campaign writes each progress line to its stream when it reports it. The progress stream
 * buffers more than the lines, and the record stream refuses the first record, which comes after
 * the two runs of the first case, so the campaign stops with the two lines of those runs and
 * nothing else written: the file holds exactly 2 lines of 54 bytes when the call returns, before
 * any flush or close by the caller. */
static void test_each_progress_line_reaches_the_file_when_it_is_reported(void)
{
    FILE *progress_stream = tmpfile();
    FILE *refused = fopen("/dev/null", "r");
    TEST_ASSERT_NOT_NULL(progress_stream);
    TEST_ASSERT_NOT_NULL(refused);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, setvbuf(progress_stream, NULL, _IOFBF, 1U << 20));
    const struct explore_progress progress = {.stream = progress_stream, .interval_runs = 1U};
    struct explore_summary summary = {0};
    struct stat file_status;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_IO_ERROR,
                          explore_run_campaign_with_progress(littlefs_scan_target(),
                                                             &program_config, NULL, &two_runs,
                                                             false, &progress, refused, &summary));
    TEST_ASSERT_EQUAL_INT(0, fstat(fileno(progress_stream), &file_status));
    TEST_ASSERT_EQUAL_UINT64(108U, (uint64_t)file_status.st_size);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(progress_stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(refused));
}

/* A record stream whose flush fails stops the campaign with IO_ERROR before the case is counted.
 * The device /dev/full accepts the buffered record and refuses it when the stream is flushed. */
static void test_a_record_stream_that_cannot_flush_stops_the_campaign(void)
{
    FILE *full = fopen("/dev/full", "wb");
    TEST_ASSERT_NOT_NULL(full);
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_IO_ERROR, explore_run_campaign_with_progress(
                                                    littlefs_scan_target(), &program_config, NULL,
                                                    &two_runs, false, NULL, full, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.run_count);
    // The buffered record cannot be written, so the close fails too and reports nothing new.
    // cppcheck-suppress nullPointerOutOfResources
    (void)fclose(full);
}

/* A progress stream whose flush fails stops the campaign with IO_ERROR at the first line, which
 * follows the first run of the first case and comes before any record. */
static void test_a_progress_stream_that_cannot_flush_stops_the_campaign(void)
{
    FILE *records = tmpfile();
    FILE *full = fopen("/dev/full", "wb");
    TEST_ASSERT_NOT_NULL(records);
    TEST_ASSERT_NOT_NULL(full);
    const struct explore_progress progress = {.stream = full, .interval_runs = 1U};
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_IO_ERROR,
                          explore_run_campaign_with_progress(littlefs_scan_target(),
                                                             &program_config, NULL, &two_runs,
                                                             false, &progress, records, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    expect_stream_text(records, "");
    // The buffered line cannot be written, so the close fails too and reports nothing new.
    // cppcheck-suppress nullPointerOutOfResources
    (void)fclose(full);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
}

/* The campaign refuses an interval of zero before any run, and a progress without a stream. */
static void test_progress_refuses_a_zero_interval_and_a_missing_stream(void)
{
    FILE *records = tmpfile();
    FILE *progress_stream = tmpfile();
    TEST_ASSERT_NOT_NULL(records);
    TEST_ASSERT_NOT_NULL(progress_stream);
    const struct explore_progress zero_interval = {.stream = progress_stream, .interval_runs = 0U};
    const struct explore_progress no_stream = {.stream = NULL, .interval_runs = 1U};
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        explore_run_campaign_with_progress(littlefs_scan_target(), &program_config, NULL, &two_runs,
                                           false, &zero_interval, records, &summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign_with_progress(littlefs_scan_target(),
                                                             &program_config, NULL, &two_runs,
                                                             false, &no_stream, records, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    expect_stream_text(records, "");
    expect_stream_text(progress_stream, "");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(progress_stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
}

/* The campaign refuses a NULL target, configuration, limits, stream and summary, as the campaigns
 * without progress do, before any run: a progress stream that comes with a NULL record stream stays
 * empty. */
static void test_campaign_with_progress_refuses_null_arguments(void)
{
    FILE *records = tmpfile();
    FILE *progress_stream = tmpfile();
    TEST_ASSERT_NOT_NULL(records);
    TEST_ASSERT_NOT_NULL(progress_stream);
    const struct explore_progress progress = {.stream = progress_stream, .interval_runs = 1U};
    const struct scan_target *target = littlefs_scan_target();
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign_with_progress(NULL, &program_config, NULL, &two_runs,
                                                             false, NULL, records, &summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign_with_progress(target, NULL, NULL, &two_runs, false,
                                                             NULL, records, &summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign_with_progress(target, &program_config, NULL, NULL,
                                                             false, NULL, records, &summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign_with_progress(target, &program_config, NULL,
                                                             &two_runs, false, &progress, NULL,
                                                             &summary));
    expect_stream_text(progress_stream, "");
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, explore_run_campaign_with_progress(
                                                            target, &program_config, NULL,
                                                            &two_runs, false, NULL, records, NULL));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(progress_stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_progress_at_interval_one_reports_every_run_and_each_case_end);
    RUN_TEST(test_progress_at_interval_two_reports_the_second_run_and_each_case_end);
    RUN_TEST(test_progress_at_the_largest_interval_reports_only_the_case_ends);
    RUN_TEST(test_erase_campaign_progress_names_the_erase_cut_and_the_case_count);
    RUN_TEST(test_progress_with_a_given_plan_reports_the_cuts_after_that_plan);
    RUN_TEST(test_records_with_progress_are_the_records_without_progress);
    RUN_TEST(test_each_record_reaches_the_file_when_its_case_ends);
    RUN_TEST(test_each_progress_line_reaches_the_file_when_it_is_reported);
    RUN_TEST(test_a_record_stream_that_cannot_flush_stops_the_campaign);
    RUN_TEST(test_a_progress_stream_that_cannot_flush_stops_the_campaign);
    RUN_TEST(test_progress_refuses_a_zero_interval_and_a_missing_stream);
    RUN_TEST(test_campaign_with_progress_refuses_null_arguments);
    return UNITY_END();
}
