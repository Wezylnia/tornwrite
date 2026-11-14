/* Each test pair puts one small store on the border of two neighbouring medium models: the store
 * has no violation under the more benign model and violates an oracle rule under the next one. The
 * stores are in boundary_stores.h, and each states what it assumes about the flash.
 *
 * The flash has 8 sectors of 64 bytes and a program unit of one byte. The measured update of the
 * workload puts one key again, after a put that made the key. The flash operations, counted from
 * the format on, are:
 * - 1 to 8: the format erases the 8 sectors;
 * - from 9: the first put, which erases the next sector and programs its record;
 * - then the update, which erases the next sector and programs its record in one, two or three
 *   programs, depending on the store.
 * So the update of the store with two programs per record is the operations 12 (erase), 13 and 14,
 * the update of the store with the marker first is 11 (erase) and 12, and the update of the other
 * two is 12 (erase), 13 (the body) and 14 (the marker).
 *
 * The models are those of the medium-model table: `clean-cut` is a clean cut before and after every
 * operation of the update; `torn-stable`, `unstable-read` and `unsettled-program` are explorations
 * of the torn-program cases with a settling program and no value change, a settling program and 1
 * or 2 value changes, and a program that does not settle and 1 or 2 value changes. Each exploration
 * chooses the units that its interrupted program completes and allows one mixed byte.
 *
 * A choice sequence is read as follows: the first choice is the number of completed units, the
 * second the state of the interrupted byte at its first access (0 unchanged, 1 programmed, 2
 * unstable), and each further choice is the value that one read of an unstable byte draws (0 reads
 * as zero, 1 as one) while the device has value changes left. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <explore/explore.h>
#include <oracle/oracle.h>
#include <refmodel/refmodel.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <unity.h>

#include "../scan/stream_checks.h"
#include "boundary_stores.h"

#define OUTCOME_BYTES      64U
#define RULE_BYTES         24U
#define MAX_CLEAN_OUTCOMES 8U
#define RUN_LIMIT          65536U
#define SECOND_BOUND       2U

static const struct scan_config boundary_config = {
    .flash_geometry = {.sector_size_bytes = BOUNDARY_SECTOR_BYTES,
                       .sector_count = BOUNDARY_SECTOR_COUNT,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
    .choose_completed_units = true,
};

static const struct explore_limits torn_stable_limits = {.max_value_changes = 0U,
                                                         .max_runs_per_case = RUN_LIMIT,
                                                         .prune_states = false,
                                                         .program_settles_unstable_bits = true,
                                                         .max_mixed_bytes = 1U};
static const struct explore_limits unstable_read_limits_1 = {.max_value_changes = 1U,
                                                             .max_runs_per_case = RUN_LIMIT,
                                                             .prune_states = false,
                                                             .program_settles_unstable_bits = true,
                                                             .max_mixed_bytes = 1U};
static const struct explore_limits unstable_read_limits_2 = {.max_value_changes = SECOND_BOUND,
                                                             .max_runs_per_case = RUN_LIMIT,
                                                             .prune_states = false,
                                                             .program_settles_unstable_bits = true,
                                                             .max_mixed_bytes = 1U};
static const struct explore_limits unsettled_limits_1 = {.max_value_changes = 1U,
                                                         .max_runs_per_case = RUN_LIMIT,
                                                         .prune_states = false,
                                                         .program_settles_unstable_bits = false,
                                                         .max_mixed_bytes = 1U};
static const struct explore_limits unsettled_limits_2 = {.max_value_changes = SECOND_BOUND,
                                                         .max_runs_per_case = RUN_LIMIT,
                                                         .prune_states = false,
                                                         .program_settles_unstable_bits = false,
                                                         .max_mixed_bytes = 1U};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Runs the update of `target` with no cut and applies the oracle checks of a campaign to it: the
 * committed state of the new value, the same state on a new instance that mounts the flash, and the
 * write probe. Returns the name of the first rule that fails, or NULL when none does. */
static const char *uncut_violation_rule(const struct scan_target *target)
{
    static const uint8_t key[BOUNDARY_KEY_BYTES] = {0x4CU, 0x00U, 0x00U, 0x00U};
    static const uint8_t first_value[BOUNDARY_VALUE_BYTES] = {
        1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U, 11U, 12U, 13U, 14U, 15U, 16U};
    static const uint8_t second_value[BOUNDARY_VALUE_BYTES] = {
        0x21U, 0x22U, 0x23U, 0x24U, 0x25U, 0x26U, 0x27U, 0x28U,
        0x29U, 0x2AU, 0x2BU, 0x2CU, 0x2DU, 0x2EU, 0x2FU, 0x30U};
    static const uint8_t probe_key[BOUNDARY_KEY_BYTES] = {0x70U, 0x00U, 0x00U, 0x00U};
    static const uint8_t probe_value[1] = {0x5AU};
    struct fsim_device *device = NULL;
    struct ref_model *after = NULL;
    void *adapter = NULL;
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    const char *rule = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_create(&boundary_config.flash_geometry,
                                                             &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->create(device, &adapter));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->format_and_mount(adapter));
    struct kv_store store = target->as_store(adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, key, sizeof(key), first_value, sizeof(first_value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.put(store.context, key, sizeof(key), second_value,
                                                  sizeof(second_value)));
    TEST_ASSERT_EQUAL_INT(REF_STATUS_OK,
                          ref_model_create(1U, sizeof(key), sizeof(second_value), &after));
    TEST_ASSERT_EQUAL_INT(
        REF_STATUS_OK, ref_model_put(after, key, sizeof(key), second_value, sizeof(second_value)));
    if (oracle_check_committed_state(&store, after, &result) == ORACLE_STATUS_VIOLATION) {
        rule = oracle_rule_name(result.rule);
    }
    target->destroy(adapter);
    adapter = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->create(device, &adapter));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->mount(adapter));
    store = target->as_store(adapter);
    if (rule == NULL &&
        oracle_check_committed_state(&store, after, &result) == ORACLE_STATUS_VIOLATION) {
        rule = oracle_rule_name(result.rule);
    }
    if (rule == NULL && oracle_check_writable_after_recovery(&store, probe_key, sizeof(probe_key),
                                                             probe_value, sizeof(probe_value),
                                                             &result) == ORACLE_STATUS_VIOLATION) {
        rule = oracle_rule_name(result.rule);
    }
    target->destroy(adapter);
    ref_model_destroy(after);
    fsim_device_destroy(device);
    return rule;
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

/* Writes `<cut operation>/<phase>/<rule>` for the clean-cut record in the `length` bytes of `line`
 * to `outcome`. Returns false, writing nothing, for the record of the nested recovery case, whose
 * choice sequence has two choices. */
static bool format_clean_cut_outcome(const char *line, size_t length, char outcome[OUTCOME_BYTES])
{
    static const char cut_key[] = "\"cut_operation_index\":";
    static const char phase_key[] = "\"choice_sequence\":[";
    static const char rule_key[] = "\"violation_rule\":";
    const char *cut = stream_find_in_line(line, length, cut_key);
    const char *phase = stream_find_in_line(line, length, phase_key);
    const char *rule = stream_find_in_line(line, length, rule_key);
    char rule_name[RULE_BYTES];

    if (cut == NULL || phase == NULL || rule == NULL) {
        TEST_FAIL_MESSAGE("a clean-cut record does not have the expected fields");
    }
    if (phase[strlen(phase_key) + 1U] != ']') {
        return false;
    }
    copy_rule_name(rule + strlen(rule_key), rule_name);
    (void)snprintf(outcome, OUTCOME_BYTES, "%llu/%c/%s", strtoull(cut + strlen(cut_key), NULL, 10),
                   phase[strlen(phase_key)], rule_name);
    return true;
}

/* Runs the scan campaign of `target` and writes, for each clean-cut record in the order of the
 * stream, one string `<cut operation>/<phase>/<rule>` to `outcomes`; the rule is `none` for a case
 * that passed. The phase is 0 for a cut before the operation and 1 for a cut after it. The record
 * of the nested recovery case, whose choice sequence has two choices, is left out. Returns the
 * number of records written, and stores the campaign's count of clean-cut cases in
 * `*campaign_count_out`. */
static size_t clean_cut_outcomes(const struct scan_target *target,
                                 char outcomes[MAX_CLEAN_OUTCOMES][OUTCOME_BYTES],
                                 uint64_t *campaign_count_out)
{
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    size_t count = 0U;

    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_campaign(target, &boundary_config, stream, &summary));
    char *text = stream_copy(stream);
    // cppcheck-suppress nullPointerOutOfResources
    (void)fclose(stream);
    for (const char *line = text; *line != '\0'; line += stream_line_length(line)) {
        const size_t length = stream_line_length(line);
        if (stream_find_in_line(line, length, "\"fault_model\":\"clean_cut\"") == NULL) {
            continue;
        }
        if (count >= MAX_CLEAN_OUTCOMES) {
            TEST_FAIL_MESSAGE("the campaign wrote more clean-cut records than the test holds");
        }
        if (format_clean_cut_outcome(line, length, outcomes[count])) {
            ++count;
        }
    }
    free(text);
    *campaign_count_out = summary.clean_cut_cases;
    return count;
}

/* Explores every program operation of the update of `target`, which must be exactly the
 * operations `cases`, with `limits`, and expects each exploration to be complete, to have no
 * violating run, and to make the runs of `run_counts`. */
static void expect_complete_without_violation(const struct scan_target *target,
                                              const struct explore_limits *limits,
                                              const uint64_t *cases, const uint64_t *run_counts,
                                              size_t case_count)
{
    uint64_t *listed = NULL;
    size_t listed_count = 0U;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_list_program_targets(target, &boundary_config,
                                                                    &listed, &listed_count));
    TEST_ASSERT_EQUAL_UINT(case_count, listed_count);
    TEST_ASSERT_EQUAL_UINT64_ARRAY(cases, listed, case_count);
    free(listed);
    for (size_t index = 0U; index < case_count; ++index) {
        struct explore_case_result result;
        char message[OUTCOME_BYTES];
        (void)snprintf(message, sizeof(message), "case %llu", (unsigned long long)cases[index]);
        TEST_ASSERT_EQUAL_INT(
            SCAN_STATUS_OK, explore_case(target, &boundary_config, cases[index], limits, &result));
        TEST_ASSERT_TRUE_MESSAGE(result.complete, message);
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(run_counts[index], result.run_count, message);
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(0U, result.violating_run_count, message);
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(0U, result.first_violation_run, message);
        TEST_ASSERT_NULL_MESSAGE(result.violation_rule, message);
        explore_case_result_destroy(&result);
    }
}

/* Explores the case `case_index` of `target` with `limits` and expects its first violating run to
 * be the run `first_run`, with the rule `rule` and the choices `choices`. It then explores the case
 * again with a run limit of `first_run - 1`, which ends with no violation, and with a run limit of
 * `first_run`, which ends with that one violating run, so that no earlier run violates. */
static void expect_first_violation(const struct scan_target *target, uint64_t case_index,
                                   const struct explore_limits *limits, uint64_t first_run,
                                   const char *rule, const uint32_t *choices, size_t choice_count)
{
    struct explore_case_result result;
    struct explore_limits shortened = *limits;

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_case(target, &boundary_config, case_index, limits, &result));
    TEST_ASSERT_TRUE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(first_run, result.first_violation_run);
    TEST_ASSERT_EQUAL_STRING(rule, result.violation_rule);
    TEST_ASSERT_EQUAL_UINT(choice_count, result.violation_choice_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(choices, result.violation_choices, choice_count);
    explore_case_result_destroy(&result);

    shortened.max_runs_per_case = first_run - 1U;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_case(target, &boundary_config, case_index, &shortened, &result));
    TEST_ASSERT_FALSE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(first_run - 1U, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.violating_run_count);
    TEST_ASSERT_NULL(result.violation_rule);
    explore_case_result_destroy(&result);

    shortened.max_runs_per_case = first_run;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          explore_case(target, &boundary_config, case_index, &shortened, &result));
    TEST_ASSERT_FALSE(result.complete);
    TEST_ASSERT_EQUAL_UINT64(first_run, result.run_count);
    TEST_ASSERT_EQUAL_UINT64(1U, result.violating_run_count);
    TEST_ASSERT_EQUAL_UINT64(first_run, result.first_violation_run);
    explore_case_result_destroy(&result);
}

/* fault-free: the store passes the oracle checks of an update that no cut interrupts. */
static void test_a_store_with_two_programs_per_record_has_no_violation_without_a_cut(void)
{
    TEST_ASSERT_NULL(uncut_violation_rule(&boundary_two_program_target));
}

/* clean-cut: the update has the operations 12 (erase), 13 (header) and 14 (value), so the campaign
 * makes 3 operations times 2 phases = 6 clean-cut cases. A cut after the header (13, phase 1) and
 * the same flash state before the value (14, phase 0) leave a record whose value is erased, which
 * is neither the old nor the new value of the key: cut_partial_value. The other four cases leave
 * the old record or the complete new one. */
static void test_a_store_with_two_programs_per_record_violates_at_the_clean_cut_between_them(void)
{
    char outcomes[MAX_CLEAN_OUTCOMES][OUTCOME_BYTES];
    uint64_t campaign_count = 0U;
    const char *const expected[] = {
        "12/0/none", "12/1/none", "13/0/none", "13/1/cut_partial_value", "14/0/cut_partial_value",
        "14/1/none"};

    const size_t count =
        clean_cut_outcomes(&boundary_two_program_target, outcomes, &campaign_count);

    TEST_ASSERT_EQUAL_UINT64(6U, campaign_count);
    TEST_ASSERT_EQUAL_UINT(6U, count);
    for (size_t index = 0U; index < 6U; ++index) {
        TEST_ASSERT_EQUAL_STRING(expected[index], outcomes[index]);
    }
}

/* clean-cut: the update has the operations 11 (erase) and 12 (the record), so the campaign makes
 * 2 operations times 2 phases = 4 clean-cut cases. Each leaves the old record or the complete new
 * one, because the record is one program that is applied whole or not at all. */
static void test_a_store_with_the_marker_first_has_no_violation_under_clean_cuts(void)
{
    char outcomes[MAX_CLEAN_OUTCOMES][OUTCOME_BYTES];
    uint64_t campaign_count = 0U;
    const char *const expected[] = {"11/0/none", "11/1/none", "12/0/none", "12/1/none"};

    const size_t count =
        clean_cut_outcomes(&boundary_marker_first_target, outcomes, &campaign_count);

    TEST_ASSERT_EQUAL_UINT64(4U, campaign_count);
    TEST_ASSERT_EQUAL_UINT(4U, count);
    for (size_t index = 0U; index < 4U; ++index) {
        TEST_ASSERT_EQUAL_STRING(expected[index], outcomes[index]);
    }
}

/* torn-stable: the record is one program of 23 bytes, the case 12. The first violating run
 * completes 4 units, so the marker and the first three key bytes are programmed, and draws the
 * fifth byte, the last byte of the key, as programmed: the record has its marker, its whole key
 * and an erased kind, which the lookup takes as a delete, so the key is absent: cut_partial_value.
 * Run 490 is the first of them: the runs before it are the 489 of the units counts 0 to 3 and of
 * the state of the fifth byte unchanged, in which the key is incomplete and the old record shows.
 */
static void test_a_store_with_the_marker_first_violates_under_torn_stable(void)
{
    const uint32_t first_choices[] = {4U, 1U};

    expect_first_violation(&boundary_marker_first_target, 12U, &torn_stable_limits, 490U,
                           "cut_partial_value", first_choices, 2U);
}

/* torn-stable: the body is the case 13 and the marker the case 14. A torn body leaves the marker
 * erased and the lookup never reads the body, so each of the 22 completed-unit counts is one run.
 * The marker is one byte of which 8 bits change, so its walk is 1 unchanged, 1 programmed, 2
 * unstable (the byte keeps its first read with no value change) and 254 mixed runs, 258 in all, and
 * each of them keeps both reads of the marker equal. */
static void test_a_store_that_reads_its_marker_twice_has_no_violation_under_torn_stable(void)
{
    const uint64_t cases[] = {13U, 14U};
    const uint64_t run_counts[] = {22U, 258U};

    expect_complete_without_violation(&boundary_double_read_target, &torn_stable_limits, cases,
                                      run_counts, 2U);
}

/* unstable-read: the marker of the case 14 is read 8 times before the value-change bound is
 * reached: by the mount, by the lookup and its second read, by the copy of the oracle and its
 * second read, by the second mount, and by the lookup of the second mount and its second read. The
 * first violating run draws the unstable state and reads 0 seven times, then 1 on the eighth read:
 * the lookup of the second mount reads the marker programmed and then erased and answers NOT_FOUND,
 * while the first mount returned the new value, so the two mounts differ: mount_divergence. The
 * runs before it are run 1 (unchanged), run 2 (programmed), run 3 (every read 0) and run 4 (a
 * change at the ninth read, which the write probe makes after every comparison). With the bound 2
 * the first violating run is the same. */
static void test_a_store_that_reads_its_marker_twice_violates_under_unstable_read(void)
{
    const uint32_t first_choices[] = {0U, 2U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U};

    expect_first_violation(&boundary_double_read_target, 14U, &unstable_read_limits_1, 5U,
                           "mount_divergence", first_choices, 10U);
    expect_first_violation(&boundary_double_read_target, 14U, &unstable_read_limits_2, 5U,
                           "mount_divergence", first_choices, 10U);
}

/* unstable-read: the mount programs the marker of the last record again, which settles its
 * unstable bits, and erases the sector after the last record, which clears a record whose marker
 * read erased. Every read after the mount agrees, so the 22 runs of the body and the 258 runs of
 * the marker, as for the store above, end with no violation, for 1 and for 2 value changes. */
static void test_a_store_that_repairs_its_marker_has_no_violation_under_unstable_read(void)
{
    const uint64_t cases[] = {13U, 14U};
    const uint64_t run_counts[] = {22U, 258U};

    expect_complete_without_violation(&boundary_repair_target, &unstable_read_limits_1, cases,
                                      run_counts, 2U);
    expect_complete_without_violation(&boundary_repair_target, &unstable_read_limits_2, cases,
                                      run_counts, 2U);
}

/* unsettled-program: the marker of the case 14 is read 5 times: by the mount, by the lookup, by
 * the copy of the oracle, by the second mount, and by the lookup of the second mount. The mount
 * programs it again, but the program does not settle the unstable bits, so it can still change. The
 * first violating run draws the unstable state and reads 0 four times, then 1 on the fifth read:
 * the lookup of the second mount reads the marker erased, after the second mount erased the older
 * record, so the key is absent while the first mount returned the new value: mount_divergence. The
 * runs before it are run 1 (unchanged), run 2 (programmed), run 3 (every read 0, six reads, the
 * sixth made by the write probe after every comparison) and run 4 (a change at the sixth read).
 * With the bound 2 the first violating run is the same. */
static void test_a_store_that_repairs_its_marker_violates_under_unsettled_program(void)
{
    const uint32_t first_choices[] = {0U, 2U, 0U, 0U, 0U, 0U, 1U};

    expect_first_violation(&boundary_repair_target, 14U, &unsettled_limits_1, 5U,
                           "mount_divergence", first_choices, 7U);
    expect_first_violation(&boundary_repair_target, 14U, &unsettled_limits_2, 5U,
                           "mount_divergence", first_choices, 7U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_store_with_two_programs_per_record_has_no_violation_without_a_cut);
    RUN_TEST(test_a_store_with_two_programs_per_record_violates_at_the_clean_cut_between_them);
    RUN_TEST(test_a_store_with_the_marker_first_has_no_violation_under_clean_cuts);
    RUN_TEST(test_a_store_with_the_marker_first_violates_under_torn_stable);
    RUN_TEST(test_a_store_that_reads_its_marker_twice_has_no_violation_under_torn_stable);
    RUN_TEST(test_a_store_that_reads_its_marker_twice_violates_under_unstable_read);
    RUN_TEST(test_a_store_that_repairs_its_marker_has_no_violation_under_unstable_read);
    RUN_TEST(test_a_store_that_repairs_its_marker_violates_under_unsettled_program);
    return UNITY_END();
}
