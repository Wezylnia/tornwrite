/* Checks the records that the campaigns of the study write for the four boundary stores against
 * their fixtures, byte for byte. The records of a store are, in order: the uncut run record, the
 * case records of its scan campaign, the closing record of that campaign, and the explore records
 * of the five limits of the study. On a mismatch, the actual records are written under the build
 * directory, and the test fails naming both files. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <explore/explore.h>
#include <scan/record.h>
#include <scan/scan.h>
#include <unity.h>

#include "../scan/stream_checks.h"
#include "boundary_stores.h"

#define RECORD_PATH_CAPACITY_BYTES    1024U
#define RECORD_MESSAGE_CAPACITY_BYTES 4096U

void setUp(void)
{
}

void tearDown(void)
{
}

/* The campaign of every boundary store: the flash of the stores, the seed of the study, and the
 * choice of the units that an interrupted program completes. */
static const struct scan_config boundary_config = {
    .flash_geometry = {.sector_size_bytes = BOUNDARY_SECTOR_BYTES,
                       .sector_count = BOUNDARY_SECTOR_COUNT,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .choose_completed_units = true,
};

/* The five limits of the study, from the most benign model to the most hostile. Each allows one
 * mixed byte and no erase deviation, and has no state pruning and no held read. */
static const struct explore_limits torn_stable_limit = {
    .max_value_changes = 0U,
    .max_runs_per_case = 65536U,
    .prune_states = false,
    .program_settles_unstable_bits = true,
    .max_mixed_bytes = 1U,
    .max_erase_deviations = 0U,
    .hold_reads_until_released = false,
};
static const struct explore_limits unstable_read_one_change_limit = {
    .max_value_changes = 1U,
    .max_runs_per_case = 65536U,
    .prune_states = false,
    .program_settles_unstable_bits = true,
    .max_mixed_bytes = 1U,
    .max_erase_deviations = 0U,
    .hold_reads_until_released = false,
};
static const struct explore_limits unstable_read_two_changes_limit = {
    .max_value_changes = 2U,
    .max_runs_per_case = 65536U,
    .prune_states = false,
    .program_settles_unstable_bits = true,
    .max_mixed_bytes = 1U,
    .max_erase_deviations = 0U,
    .hold_reads_until_released = false,
};
static const struct explore_limits unsettled_program_one_change_limit = {
    .max_value_changes = 1U,
    .max_runs_per_case = 65536U,
    .prune_states = false,
    .program_settles_unstable_bits = false,
    .max_mixed_bytes = 1U,
    .max_erase_deviations = 0U,
    .hold_reads_until_released = false,
};
static const struct explore_limits unsettled_program_two_changes_limit = {
    .max_value_changes = 2U,
    .max_runs_per_case = 65536U,
    .prune_states = false,
    .program_settles_unstable_bits = false,
    .max_mixed_bytes = 1U,
    .max_erase_deviations = 0U,
    .hold_reads_until_released = false,
};

/* Writes the explore records of the five limits, from the most benign model to the most hostile, to
 * `stream`. */
static void write_explore_records(const struct scan_target *target, FILE *stream)
{
    const struct explore_limits *const limits[] = {
        &torn_stable_limit,
        &unstable_read_one_change_limit,
        &unstable_read_two_changes_limit,
        &unsettled_program_one_change_limit,
        &unsettled_program_two_changes_limit,
    };
    for (size_t index = 0U; index < sizeof(limits) / sizeof(limits[0]); ++index) {
        struct explore_summary summary = {0};
        TEST_ASSERT_EQUAL_INT(
            SCAN_STATUS_OK,
            explore_run_campaign(target, &boundary_config, limits[index], stream, &summary));
    }
}

/* Writes the closing record of the scan campaign with its counts, as the scan tool writes it. */
static void write_closing_record(const struct scan_target *target,
                                 const struct scan_summary *campaign_summary, FILE *stream)
{
    const struct scan_campaign_end_record end = {
        .library = target->name,
        .workload_seed = boundary_config.workload_seed,
        .record_count = campaign_summary->record_count,
        .violation_count = campaign_summary->violation_count,
    };
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_campaign_end_write(stream, &end));
}

/* Writes the records of one store, in the order of the study, to `stream`. */
static void write_store_records(const struct scan_target *target, FILE *stream)
{
    struct scan_summary uncut_summary = {0};
    struct scan_summary campaign_summary = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_uncut_target(target, &boundary_config, stream, &uncut_summary));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_campaign(target, &boundary_config, stream, &campaign_summary));
    write_closing_record(target, &campaign_summary, stream);
    write_explore_records(target, stream);
}

/* Returns the text of the fixture at `path`, which the caller frees. Fails the test when the
 * fixture cannot be opened. */
static char *read_fixture(const char *path)
{
    FILE *fixture = fopen(path, "rb");
    TEST_ASSERT_NOT_NULL_MESSAGE(fixture, path);
    char *text = stream_copy(fixture);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(fixture));
    return text;
}

/* Writes `text` to the file at `path`. The comparison fails on its own when the file cannot be
 * written, so the result of the write is not checked. */
static void write_actual(const char *path, const char *text)
{
    FILE *actual = fopen(path, "wb");
    if (actual != NULL) {
        (void)fwrite(text, 1U, strlen(text), actual);
        (void)fclose(actual);
    }
}

/* Checks that the records of `target` equal its fixture byte for byte. The records are JSON Lines
 * text without NUL bytes, so the comparison of the two texts is a comparison of their bytes. On a
 * mismatch, writes the actual records under the build directory and fails, naming both files. */
static void expect_records_match_fixture(const struct scan_target *target)
{
    char fixture_path[RECORD_PATH_CAPACITY_BYTES];
    char actual_path[RECORD_PATH_CAPACITY_BYTES];
    char message[RECORD_MESSAGE_CAPACITY_BYTES];
    (void)snprintf(fixture_path, sizeof(fixture_path), "%s/%s.jsonl", BOUNDARY_FIXTURE_DIRECTORY,
                   target->name);
    (void)snprintf(actual_path, sizeof(actual_path), "%s/%s-actual.jsonl",
                   BOUNDARY_ACTUAL_DIRECTORY, target->name);
    (void)snprintf(message, sizeof(message),
                   "records of %s differ from %s; the actual records are written to %s",
                   target->name, fixture_path, actual_path);

    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    write_store_records(target, stream);
    char *records = stream_copy(stream);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    char *fixture = read_fixture(fixture_path);

    const bool matches = strcmp(records, fixture) == 0;
    if (!matches) {
        write_actual(actual_path, records);
    }
    free(fixture);
    free(records);
    TEST_ASSERT_TRUE_MESSAGE(matches, message);
}

void test_two_program_store_records_match_their_fixture(void)
{
    expect_records_match_fixture(&boundary_two_program_target);
}

void test_marker_first_store_records_match_their_fixture(void)
{
    expect_records_match_fixture(&boundary_marker_first_target);
}

void test_double_read_store_records_match_their_fixture(void)
{
    expect_records_match_fixture(&boundary_double_read_target);
}

void test_repairing_store_records_match_their_fixture(void)
{
    expect_records_match_fixture(&boundary_repair_target);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_two_program_store_records_match_their_fixture);
    RUN_TEST(test_marker_first_store_records_match_their_fixture);
    RUN_TEST(test_double_read_store_records_match_their_fixture);
    RUN_TEST(test_repairing_store_records_match_their_fixture);
    return UNITY_END();
}
