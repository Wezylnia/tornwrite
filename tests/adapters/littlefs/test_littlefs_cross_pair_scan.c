#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <unity.h>

#include "stream_checks.h"

/* The scan campaign of the cross-pair LittleFS target, and of the staged target beside it, on 16
 * sectors of 4096 bytes with 16-byte units and seed 0x20261018.
 *
 * The cross-pair put writes the staging file in the root and renames it into the directory
 * `values`, so its rename commits twice: first in `values`, then in the root, where the commit
 * deletes the staging entry. Between the two commits the medium holds a pending move that hides the
 * staging entry. In the root, `t<key>` sorts before `values` and the superblock entry is first, so
 * the staging entry has the id 1 and `values` has the id 2, and the pending move hides `values`
 * (littlefs#1227): every key reads as absent, and the oracle reports cut_partial_value.
 *
 * The flash operations are counted from the creation of the device, reads included. The update of
 * the cross-pair target has 124 operations, from 107 to 230, and four programs:
 * - 111: the commit that creates the staging file when it is opened;
 * - 113: the commit that writes the value when the file is closed;
 * - 216: the first commit of the rename, in `values`;
 * - 229: the second commit of the rename, in the root.
 * A clean cut after operation 216 or before operation 229 leaves the pending move on the medium,
 * and so does every cut between them: the 12 reads of operations 217 to 228 do not change it. The
 * campaign cuts before and after each operation, so the violating clean-cut cases are 216 after,
 * 217 to 228 before and after, and 229 before: 1 + 24 + 1 = 26. The torn program of operation 229
 * leaves the same state, so the campaign has 27 violations. The update of the staged target has
 * 80 operations and three programs, because its rename stays in one directory and commits once. */

#define OUTCOME_BYTES         64U
#define RULE_BYTES            24U
#define MAX_OUTCOMES          256U
#define FIRST_UPDATE_BYTES    107U
#define UPDATE_OPERATIONS     124U
#define FIRST_RENAME_PROGRAM  216U
#define SECOND_RENAME_PROGRAM 229U
#define PHASE_BEFORE          '0'
#define PHASE_AFTER           '1'

static const struct scan_config scan_test_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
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

/* Copies the name of the rule that starts at `rule`, the text after "violation_rule": in a record,
 * into `name`: the quoted name, or `none` for null. */
static void copy_rule_name(const char *rule, char name[RULE_BYTES])
{
    (void)snprintf(name, RULE_BYTES, "none");
    if (*rule == '"') {
        const char *end = strchr(rule + 1, '"');
        TEST_ASSERT_NOT_NULL(end);
        (void)snprintf(name, RULE_BYTES, "%.*s", (int)(end - rule - 1), rule + 1);
    }
}

/* Writes `<cut operation>/<phase>/<rule>` for the record in the `length` bytes of `line` to
 * `outcome`; the phase is the single choice of a clean cut, and `-` for a record without one.
 * Returns false, writing nothing, for the record of the nested recovery case, whose choice
 * sequence has two choices. */
static bool format_outcome(const char *line, size_t length, bool clean, char outcome[OUTCOME_BYTES])
{
    static const char cut_key[] = "\"cut_operation_index\":";
    static const char phase_key[] = "\"choice_sequence\":[";
    static const char rule_key[] = "\"violation_rule\":";
    const char *cut = stream_find_in_line(line, length, cut_key);
    const char *phase = stream_find_in_line(line, length, phase_key);
    const char *rule = stream_find_in_line(line, length, rule_key);
    char rule_name[RULE_BYTES];

    if (cut == NULL || phase == NULL || rule == NULL) {
        TEST_FAIL_MESSAGE("a record does not have the expected fields");
    }
    if (clean && phase[strlen(phase_key) + 1U] != ']') {
        return false;
    }
    copy_rule_name(rule + strlen(rule_key), rule_name);
    (void)snprintf(outcome, OUTCOME_BYTES, "%llu/%c/%s", strtoull(cut + strlen(cut_key), NULL, 10),
                   clean ? phase[strlen(phase_key)] : '-', rule_name);
    return true;
}

/* Runs the campaign of `target`, stores its summary in `summary_out`, and writes one outcome
 * string for each record of the fault model `model` (`clean_cut` or `torn_program`), in the order
 * of the stream. Returns the number of outcomes. */
static size_t campaign_outcomes(const struct scan_target *target, const char *model,
                                char outcomes[MAX_OUTCOMES][OUTCOME_BYTES],
                                struct scan_summary *summary_out)
{
    char key[OUTCOME_BYTES];
    FILE *stream = tmpfile();
    size_t count = 0U;
    const bool clean = strcmp(model, "clean_cut") == 0;

    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_campaign(target, &scan_test_config, stream, summary_out));
    (void)snprintf(key, sizeof(key), "\"fault_model\":\"%s\"", model);
    char *text = stream_copy(stream);
    // cppcheck-suppress nullPointerOutOfResources
    (void)fclose(stream);
    for (const char *line = text; *line != '\0'; line += stream_line_length(line)) {
        const size_t length = stream_line_length(line);
        if (stream_find_in_line(line, length, key) == NULL) {
            continue;
        }
        if (count >= MAX_OUTCOMES) {
            TEST_FAIL_MESSAGE("the campaign wrote more records than the test holds");
        }
        if (format_outcome(line, length, clean, outcomes[count])) {
            ++count;
        }
    }
    free(text);
    return count;
}

static void assert_program_operations(const struct scan_target *target, const uint64_t *expected,
                                      size_t expected_count)
{
    uint64_t *listed = NULL;
    size_t listed_count = 0U;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_list_program_targets(target, &scan_test_config,
                                                                    &listed, &listed_count));
    TEST_ASSERT_EQUAL_UINT(expected_count, listed_count);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(expected, listed, expected_count);
    free(listed);
}

static void
test_the_update_of_the_cross_pair_target_has_two_programs_for_the_file_and_two_for_the_rename(void)
{
    const uint64_t expected[] = {111U, 113U, FIRST_RENAME_PROGRAM, SECOND_RENAME_PROGRAM};

    assert_program_operations(littlefs_cross_pair_scan_target(), expected, 4U);
}

static void
test_the_update_of_the_staged_target_has_three_programs_because_its_rename_commits_once(void)
{
    const uint64_t expected[] = {34U, 36U, 108U};

    assert_program_operations(littlefs_scan_target(), expected, 3U);
}

/* Returns the outcome that the clean cut `index` of the campaign has: the cuts are before and
 * after each operation of the update, in the order of the operations. */
static void expected_clean_cut_outcome(size_t index, char outcome[OUTCOME_BYTES])
{
    const uint64_t cut = FIRST_UPDATE_BYTES + (index / 2U);
    const char phase = (index % 2U) == 0U ? PHASE_BEFORE : PHASE_AFTER;
    const bool pending_move = (cut == FIRST_RENAME_PROGRAM && phase == PHASE_AFTER) ||
                              (cut > FIRST_RENAME_PROGRAM && cut < SECOND_RENAME_PROGRAM) ||
                              (cut == SECOND_RENAME_PROGRAM && phase == PHASE_BEFORE);

    (void)snprintf(outcome, OUTCOME_BYTES, "%llu/%c/%s", (unsigned long long)cut, phase,
                   pending_move ? "cut_partial_value" : "none");
}

static void test_the_campaign_reaches_the_pending_move_between_the_two_commits_of_the_rename(void)
{
    static char clean[MAX_OUTCOMES][OUTCOME_BYTES];
    static char torn[MAX_OUTCOMES][OUTCOME_BYTES];
    struct scan_summary summary = {0};
    const char *const expected_torn[] = {"111/-/none", "113/-/none", "216/-/none",
                                         "229/-/cut_partial_value"};

    const size_t clean_count =
        campaign_outcomes(littlefs_cross_pair_scan_target(), "clean_cut", clean, &summary);
    TEST_ASSERT_EQUAL_UINT64(254U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(248U, summary.clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(4U, summary.torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.torn_erase_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.nested_recovery_cases);
    TEST_ASSERT_EQUAL_UINT64(27U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(UPDATE_OPERATIONS, summary.flash_operations_per_update);
    TEST_ASSERT_EQUAL_UINT(2U * UPDATE_OPERATIONS, clean_count);
    for (size_t index = 0U; index < clean_count; ++index) {
        char expected[OUTCOME_BYTES];
        expected_clean_cut_outcome(index, expected);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(expected, clean[index], expected);
    }
    TEST_ASSERT_EQUAL_UINT(
        4U, campaign_outcomes(littlefs_cross_pair_scan_target(), "torn_program", torn, &summary));
    for (size_t index = 0U; index < 4U; ++index) {
        TEST_ASSERT_EQUAL_STRING(expected_torn[index], torn[index]);
    }
}

static bool supports_sector_count(const struct scan_target *target, size_t sector_count)
{
    struct fsim_geometry geometry = scan_test_config.flash_geometry;

    geometry.sector_count = sector_count;
    return target->supports_geometry(&geometry);
}

/* The root pair takes two sectors and the pair of `values` takes two more, so the cross-pair target
 * takes a volume of four sectors and refuses one of three, where its format fails. The staged
 * target needs only the root pair. */
static void test_the_cross_pair_target_needs_four_sectors_for_the_root_and_for_values(void)
{
    TEST_ASSERT_TRUE(supports_sector_count(littlefs_cross_pair_scan_target(), 4U));
    TEST_ASSERT_FALSE(supports_sector_count(littlefs_cross_pair_scan_target(), 3U));
    TEST_ASSERT_FALSE(supports_sector_count(littlefs_cross_pair_scan_target(), 2U));
    TEST_ASSERT_TRUE(supports_sector_count(littlefs_scan_target(), 3U));
    TEST_ASSERT_TRUE(supports_sector_count(littlefs_scan_target(), 2U));
}

static void test_the_campaign_of_the_cross_pair_target_refuses_a_volume_of_three_sectors(void)
{
    struct scan_config config = scan_test_config;
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();

    TEST_ASSERT_NOT_NULL(stream);
    config.flash_geometry.sector_count = 3U;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_campaign(littlefs_cross_pair_scan_target(), &config, stream, &summary));
    // cppcheck-suppress nullPointerOutOfResources
    (void)fclose(stream);
}

/* The staged target runs the same campaign with 160 clean-cut cases and no violation: its rename
 * stays in one metadata pair, so no pending move is left on the medium. */
static void test_the_staged_target_has_no_violation_on_the_same_campaign(void)
{
    static char clean[MAX_OUTCOMES][OUTCOME_BYTES];
    struct scan_summary summary = {0};

    const size_t clean_count =
        campaign_outcomes(littlefs_scan_target(), "clean_cut", clean, &summary);
    TEST_ASSERT_EQUAL_UINT64(165U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(160U, summary.clean_cut_cases);
    TEST_ASSERT_EQUAL_UINT64(3U, summary.torn_program_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.weak_sector_cases);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.nested_recovery_cases);
    TEST_ASSERT_EQUAL_UINT64(0U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT64(80U, summary.flash_operations_per_update);
    TEST_ASSERT_EQUAL_UINT(160U, clean_count);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(
        test_the_update_of_the_cross_pair_target_has_two_programs_for_the_file_and_two_for_the_rename);
    RUN_TEST(
        test_the_update_of_the_staged_target_has_three_programs_because_its_rename_commits_once);
    RUN_TEST(test_the_campaign_reaches_the_pending_move_between_the_two_commits_of_the_rename);
    RUN_TEST(test_the_cross_pair_target_needs_four_sectors_for_the_root_and_for_values);
    RUN_TEST(test_the_campaign_of_the_cross_pair_target_refuses_a_volume_of_three_sectors);
    RUN_TEST(test_the_staged_target_has_no_violation_on_the_same_campaign);
    return UNITY_END();
}
