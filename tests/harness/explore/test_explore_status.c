/* The status file of a campaign.
 *
 * A campaign that is given a status path rewrites that file after every run with one line: the case
 * number and count, the cut operation index, the runs of the case so far, its violating runs, and
 * the runs of the whole campaign so far. The file is written under the name `<path>.tmp` and
 * renamed over the path, so a reader sees a whole line, and the line replaces the earlier one. The
 * campaign here is the littlefs update of seed 0x20261018 that the progress tests describe: three
 * program operations (the cuts 33, 193 and 216) that a limit of two runs per case stops, so the
 * campaign makes 6 runs. Its erase campaign is the preload update, whose one erase operation is the
 * cut 105.
 *
 * Statuses that no test returns: NO_MEMORY and DEVICE_ERROR, which the campaign returns when a
 * layer below fails, as the case tests describe. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <explore/explore.h>
#include <littlefs_kv/scan_target.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "stream_checks.h"

#define LAST_RUN_STATUS          "explore-status-last-run.status"
#define REWRITTEN_STATUS         "explore-status-rewritten.status"
#define ERASE_STATUS             "explore-status-erase.status"
#define TOGETHER_STATUS          "explore-status-together.status"
#define IDENTICAL_STATUS         "explore-status-identical.status"
#define UNREACHED_STATUS         "explore-status-unreached.status"
#define MISSING_DIRECTORY_STATUS "explore-status-missing-directory/campaign.status"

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

/* Asserts that the file at `path` holds exactly `expected`. */
static void expect_file_text(const char *path, const char *expected)
{
    FILE *file = fopen(path, "rb");
    TEST_ASSERT_NOT_NULL(file);
    // cppcheck-suppress nullPointerOutOfResources
    expect_stream_text(file, expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(file));
}

/* Asserts that no file exists at `path`. */
static void expect_no_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file != NULL) {
        (void)fclose(file);
        TEST_FAIL_MESSAGE("a file exists where none is expected");
    }
}

/* Writes the name of the temporary file of the status file at `path` into `buffer`, which holds
 * `size` bytes. */
static void temporary_name(const char *path, char *buffer, size_t size)
{
    const int length = snprintf(buffer, size, "%s.tmp", path);
    if (length < 0 || (size_t)length >= size) {
        TEST_FAIL_MESSAGE("the temporary name does not fit its buffer");
    }
}

/* Removes the status file at `path` and the temporary file that it is written under. */
static void remove_status(const char *path)
{
    char temporary[128];
    temporary_name(path, temporary, sizeof(temporary));
    (void)remove(path);
    (void)remove(temporary);
}

/* Asserts that no temporary file is left beside the status file at `path`. */
static void expect_no_temporary_file(const char *path)
{
    char temporary[128];
    temporary_name(path, temporary, sizeof(temporary));
    expect_no_file(temporary);
}

/* A completed campaign leaves the status of its last run: the third case, its second run, and the
 * six runs of the three cases. No progress stream is given, so the status stands alone, and the
 * interval that no case reaches does not hold the status back. */
static void test_status_after_a_campaign_is_the_last_run_of_the_last_case(void)
{
    remove_status(LAST_RUN_STATUS);
    FILE *records = tmpfile();
    TEST_ASSERT_NOT_NULL(records);
    const struct explore_progress progress = {
        .stream = NULL, .interval_runs = UINT64_MAX, .status_path = LAST_RUN_STATUS};
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_run_campaign_with_progress(
                                              littlefs_scan_target(), &program_config, NULL,
                                              &two_runs, false, &progress, records, &summary));
    TEST_ASSERT_EQUAL_UINT64(6U, summary.run_count);
    expect_file_text(LAST_RUN_STATUS,
                     "case=3 cases=3 cut=216 runs=2 violating_runs=0 total_runs=6\n");
    expect_no_temporary_file(LAST_RUN_STATUS);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
    remove_status(LAST_RUN_STATUS);
}

/* The status is rewritten after every run, not appended and not held for the end of a case: the
 * record stream refuses the first record, which comes after the two runs of the first case, so the
 * campaign stops there and the file holds one line, that of the second run. The interval that no
 * case reaches would write no progress line in that time. */
static void test_status_is_rewritten_after_every_run_and_not_appended(void)
{
    remove_status(REWRITTEN_STATUS);
    FILE *refused = fopen("/dev/null", "r");
    TEST_ASSERT_NOT_NULL(refused);
    const struct explore_progress progress = {
        .stream = NULL, .interval_runs = UINT64_MAX, .status_path = REWRITTEN_STATUS};
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_IO_ERROR,
                          explore_run_campaign_with_progress(littlefs_scan_target(),
                                                             &program_config, NULL, &two_runs,
                                                             false, &progress, refused, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    expect_file_text(REWRITTEN_STATUS,
                     "case=1 cases=3 cut=33 runs=2 violating_runs=0 total_runs=2\n");
    expect_no_temporary_file(REWRITTEN_STATUS);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(refused));
    remove_status(REWRITTEN_STATUS);
}

/* The erase campaign writes the status of its one case at the cut of the erase operation. */
static void test_erase_campaign_status_names_the_erase_cut(void)
{
    remove_status(ERASE_STATUS);
    FILE *records = tmpfile();
    TEST_ASSERT_NOT_NULL(records);
    const struct explore_progress progress = {
        .stream = NULL, .interval_runs = 1U, .status_path = ERASE_STATUS};
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_run_campaign_with_progress(
                                              littlefs_scan_target(), &erase_config, NULL, &one_run,
                                              true, &progress, records, &summary));
    expect_file_text(ERASE_STATUS, "case=1 cases=1 cut=105 runs=1 violating_runs=0 total_runs=1\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
    remove_status(ERASE_STATUS);
}

/* A campaign given a progress stream and a status path writes both: the three case end lines of the
 * progress stream, which the interval that no case reaches leaves alone, and the status of the last
 * run. */
static void test_status_and_progress_lines_are_written_together(void)
{
    remove_status(TOGETHER_STATUS);
    FILE *records = tmpfile();
    FILE *progress_stream = tmpfile();
    TEST_ASSERT_NOT_NULL(records);
    TEST_ASSERT_NOT_NULL(progress_stream);
    const struct explore_progress progress = {
        .stream = progress_stream, .interval_runs = UINT64_MAX, .status_path = TOGETHER_STATUS};
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_run_campaign_with_progress(
                                              littlefs_scan_target(), &program_config, NULL,
                                              &two_runs, false, &progress, records, &summary));
    expect_stream_text(progress_stream, "case=1 cases=3 cut=33 runs=2 violating_runs=0 ended=1\n"
                                        "case=2 cases=3 cut=193 runs=2 violating_runs=0 ended=1\n"
                                        "case=3 cases=3 cut=216 runs=2 violating_runs=0 ended=1\n");
    expect_file_text(TOGETHER_STATUS,
                     "case=3 cases=3 cut=216 runs=2 violating_runs=0 total_runs=6\n");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(progress_stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
    remove_status(TOGETHER_STATUS);
}

/* The records of a campaign with a status path and a progress stream are the bytes of the records
 * of a campaign without them. */
static void test_records_with_a_status_file_are_the_records_without_it(void)
{
    remove_status(IDENTICAL_STATUS);
    FILE *plain_records = tmpfile();
    FILE *reported_records = tmpfile();
    FILE *progress_stream = tmpfile();
    TEST_ASSERT_NOT_NULL(plain_records);
    TEST_ASSERT_NOT_NULL(reported_records);
    TEST_ASSERT_NOT_NULL(progress_stream);
    const struct explore_progress progress = {
        .stream = progress_stream, .interval_runs = 1U, .status_path = IDENTICAL_STATUS};
    struct explore_summary plain = {0};
    struct explore_summary reported = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_run_campaign(littlefs_scan_target(), &program_config, &two_runs,
                                               plain_records, &plain));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        explore_run_campaign_with_progress(littlefs_scan_target(), &program_config, NULL, &two_runs,
                                           false, &progress, reported_records, &reported));
    char *plain_text = stream_copy(plain_records);
    char *reported_text = stream_copy(reported_records);
    TEST_ASSERT_EQUAL_UINT64(3U, plain.record_count);
    TEST_ASSERT_EQUAL_UINT64(3U, reported.record_count);
    TEST_ASSERT_EQUAL_STRING(plain_text, reported_text);
    free(plain_text);
    free(reported_text);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(progress_stream));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(reported_records));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(plain_records));
    remove_status(IDENTICAL_STATUS);
}

/* A status file that cannot be written stops the campaign with IO_ERROR at the first run, before
 * any record. */
static void test_status_in_a_missing_directory_stops_the_campaign_at_the_first_run(void)
{
    FILE *records = tmpfile();
    TEST_ASSERT_NOT_NULL(records);
    const struct explore_progress progress = {
        .stream = NULL, .interval_runs = 1U, .status_path = MISSING_DIRECTORY_STATUS};
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_IO_ERROR,
                          explore_run_campaign_with_progress(littlefs_scan_target(),
                                                             &program_config, NULL, &two_runs,
                                                             false, &progress, records, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    expect_stream_text(records, "");
    expect_no_file(MISSING_DIRECTORY_STATUS);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
}

/* A plan that is not reached leaves a campaign with no case, so no status file is written. */
static void test_a_campaign_without_cases_writes_no_status(void)
{
    remove_status(UNREACHED_STATUS);
    const struct scan_preload_plan not_reached = {false, 0U};
    FILE *records = tmpfile();
    TEST_ASSERT_NOT_NULL(records);
    const struct explore_progress progress = {
        .stream = NULL, .interval_runs = 1U, .status_path = UNREACHED_STATUS};
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, explore_run_campaign_with_progress(
                                              littlefs_scan_target(), &erase_config, &not_reached,
                                              &one_run, false, &progress, records, &summary));
    TEST_ASSERT_TRUE(summary.preload_not_reached);
    expect_no_file(UNREACHED_STATUS);
    expect_no_temporary_file(UNREACHED_STATUS);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
}

/* The campaign refuses an empty status path, and a progress with neither a stream nor a status
 * path, before any run. */
static void test_campaign_refuses_an_empty_status_path_and_no_output(void)
{
    FILE *records = tmpfile();
    TEST_ASSERT_NOT_NULL(records);
    const struct explore_progress empty_path = {
        .stream = NULL, .interval_runs = 1U, .status_path = ""};
    const struct explore_progress no_output = {
        .stream = NULL, .interval_runs = 1U, .status_path = NULL};
    struct explore_summary summary = {0};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        explore_run_campaign_with_progress(littlefs_scan_target(), &program_config, NULL, &two_runs,
                                           false, &empty_path, records, &summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          explore_run_campaign_with_progress(littlefs_scan_target(),
                                                             &program_config, NULL, &two_runs,
                                                             false, &no_output, records, &summary));
    TEST_ASSERT_EQUAL_UINT64(0U, summary.record_count);
    expect_stream_text(records, "");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(records));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_status_after_a_campaign_is_the_last_run_of_the_last_case);
    RUN_TEST(test_status_is_rewritten_after_every_run_and_not_appended);
    RUN_TEST(test_erase_campaign_status_names_the_erase_cut);
    RUN_TEST(test_status_and_progress_lines_are_written_together);
    RUN_TEST(test_records_with_a_status_file_are_the_records_without_it);
    RUN_TEST(test_status_in_a_missing_directory_stops_the_campaign_at_the_first_run);
    RUN_TEST(test_a_campaign_without_cases_writes_no_status);
    RUN_TEST(test_campaign_refuses_an_empty_status_path_and_no_output);
    return UNITY_END();
}
