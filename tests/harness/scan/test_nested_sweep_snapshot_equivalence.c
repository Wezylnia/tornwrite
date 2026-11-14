#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <choice/choice.h>
#include <flashdb_kv/scan_target.h>
#include <scan/nested_sweep.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "scan_internal.h"

/* Checks that the nested sweep, which copies the state of each first-level cut from one run of the
 * update, reports the same nested cases as a replay of the update from the start of a new device.
 * The configuration is the FlashDB configuration of the nested sweep run: the 16x4096-prog1
 * geometry, the workload seed, the preload and the resident keys. The check covers 21 first-level
 * cuts in three groups of seven: the first operations of the update, the operations around its
 * middle, and the last operations. For each cut it compares the number of nested cases with the
 * replay's operation count of the recovery mount, and the first and the last nested case with the
 * replay's outcome. Each replay runs the whole preload again, so the check takes tens of minutes
 * and is not part of CTest: build the target test_nested_sweep_snapshot_equivalence and run it by
 * hand. It prints one line per cut. */

#define EQUIVALENCE_SEED         UINT64_C(539365400)
#define EQUIVALENCE_SECTOR_BYTES 4096U
#define EQUIVALENCE_SECTOR_COUNT 16U
#define GROUP_CUT_COUNT          7U
#define GROUP_COUNT              3U
#define NESTED_CHOICE_COUNT      2U

struct cut_group {
    uint64_t first_offset;
    uint64_t last_offset;
};

/* The first, the middle and the last seven first-level cuts of the update of the FlashDB
 * configuration, after its preload. */
static const struct cut_group cut_groups[GROUP_COUNT] = {
    {1U, 7U},
    {5213U, 5219U},
    {10426U, 10432U},
};

/* The draws of every nested case: they are the same as the draws of the nested sweep. */
static const uint32_t nested_choices[NESTED_CHOICE_COUNT] = {0U, 0U};

static const struct scan_config config = {
    .flash_geometry = {.sector_size_bytes = EQUIVALENCE_SECTOR_BYTES,
                       .sector_count = EQUIVALENCE_SECTOR_COUNT,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = EQUIVALENCE_SEED,
    .preload_before_update = true,
    .resident_keys = true};

struct nested_outcome {
    uint64_t nested_cut_index;
    const char *violation_rule;
    const char *details;
};

/* The sweep's outcomes of one first-level cut: the number of its nested cases, the first and the
 * last of them. */
struct cut_record {
    uint64_t cut_operation_index;
    uint64_t nested_case_count;
    struct nested_outcome first;
    struct nested_outcome last;
};

struct group_log {
    struct cut_record cuts[GROUP_CUT_COUNT];
    size_t cut_count;
    bool overflowed;
};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Opens the stream that a sweep writes its records to. */
static FILE *open_record_stream(void)
{
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    return stream;
}

/* The hook of the sweep: it keeps the first and the last nested case of each first-level cut, and
 * the number of nested cases of the cut. A cut that does not fit in the log marks it as overflowed.
 */
static void record_nested_case(void *context, uint64_t cut_operation_index,
                               uint64_t nested_cut_index, const char *violation_rule,
                               const char *details)
{
    struct group_log *log = context;
    const struct nested_outcome outcome = {nested_cut_index, violation_rule, details};
    if (log->cut_count == 0U ||
        log->cuts[log->cut_count - 1U].cut_operation_index != cut_operation_index) {
        if (log->cut_count == GROUP_CUT_COUNT) {
            log->overflowed = true;
            return;
        }
        log->cuts[log->cut_count] = (struct cut_record){cut_operation_index, 0U, outcome, outcome};
        log->cut_count++;
    }
    struct cut_record *cut = &log->cuts[log->cut_count - 1U];
    cut->nested_case_count++;
    cut->last = outcome;
}

/* Builds the campaign of the sweep for the configuration: the preload plan is the sweep's plan. */
static void build_campaign(const struct scan_target *target, struct scan_campaign *campaign)
{
    struct scan_preload_plan plan = {false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_plan_preload(target, &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    *campaign = (struct scan_campaign){.target = target,
                                       .geometry = config.flash_geometry,
                                       .erase_starts_with_pre_program =
                                           config.erase_starts_with_pre_program,
                                       .retry_interrupted_update = config.retry_interrupted_update,
                                       .filler_put_count = plan.filler_put_count,
                                       .preload_before_update = config.preload_before_update,
                                       .resident_keys = config.resident_keys};
}

/* Replays the update on a new device up to the clean cut at `offset`, then destroys the library
 * instance and reopens the device, which is the state that a nested case starts from. */
static void replay_cut(const struct scan_campaign *campaign, uint64_t offset,
                       struct choice_driver *choices, struct scan_case *scan_case)
{
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_prepare_nested_case(campaign, EQUIVALENCE_SEED,
                                                                   offset, choices, scan_case));
}

/* The number of operations of the recovery mount of the first-level cut at `offset`, from a replay
 * with no cut. */
static uint64_t replay_recovery_count(const struct scan_campaign *campaign, uint64_t offset)
{
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    struct fsim_stats before = {0U, 0U};
    struct fsim_stats after = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(nested_choices, NESTED_CHOICE_COUNT, &choices));
    replay_cut(campaign, offset, choices, &scan_case);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_create_adapter(&scan_case, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(scan_case.device, &before));
    /* A mount that fails still has its operations counted, so its status is not checked. */
    const enum scan_status mount_status = scan_case_mount(&scan_case);
    (void)mount_status;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(scan_case.device, &after));
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return after.operation_count - before.operation_count;
}

/* The outcome of the nested case that cuts the first mount at its `nested_offset` operation, from a
 * replay of the first-level cut at `offset`. */
static struct nested_outcome replay_nested_case(const struct scan_campaign *campaign,
                                                uint64_t offset, uint64_t nested_offset)
{
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    uint64_t cut_index = 0U;
    const char *rule = NULL;
    const char *details = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(nested_choices, NESTED_CHOICE_COUNT, &choices));
    replay_cut(campaign, offset, choices, &scan_case);
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_check_nested_mount(&scan_case, choices, nested_offset, &cut_index, &rule, &details));
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return (struct nested_outcome){cut_index, rule, details};
}

/* Checks that a nested outcome of the sweep equals the replay's outcome of the same nested case. */
static void expect_same_outcome(const struct nested_outcome *swept,
                                const struct nested_outcome *replayed)
{
    TEST_ASSERT_EQUAL_UINT64(replayed->nested_cut_index, swept->nested_cut_index);
    if (replayed->violation_rule == NULL) {
        TEST_ASSERT_NULL(swept->violation_rule);
    } else {
        TEST_ASSERT_EQUAL_STRING(replayed->violation_rule, swept->violation_rule);
        TEST_ASSERT_EQUAL_STRING(replayed->details, swept->details);
    }
}

/* Checks one first-level cut of the sweep against the replays: the number of its nested cases, and
 * the outcomes of its first and its last nested case. */
static void check_cut_against_replays(const struct scan_campaign *campaign, uint64_t offset,
                                      const struct cut_record *cut)
{
    const uint64_t recovery_count = replay_recovery_count(campaign, offset);
    TEST_ASSERT_EQUAL_UINT64(recovery_count, cut->nested_case_count);
    const struct nested_outcome first = replay_nested_case(campaign, offset, 1U);
    expect_same_outcome(&cut->first, &first);
    const struct nested_outcome last = replay_nested_case(campaign, offset, recovery_count);
    expect_same_outcome(&cut->last, &last);
    printf("cut offset=%" PRIu64 " cut_operation_index=%" PRIu64 " nested_cases=%" PRIu64
           " first_nested_cut=%" PRIu64 " last_nested_cut=%" PRIu64 " equal=yes\n",
           offset, cut->cut_operation_index, cut->nested_case_count, cut->first.nested_cut_index,
           cut->last.nested_cut_index);
}

/* Runs the sweep over one group of first-level cuts and checks each of its cuts against the
 * replays. The cut of offset k is at the base operation count plus k, so the base is the same for
 * all cuts of the group. */
static void check_group(const struct scan_target *target, const struct scan_campaign *campaign,
                        const struct cut_group *group)
{
    struct group_log log = {0};
    struct scan_nested_sweep_totals totals = {0U, 0U, 0U};
    FILE *stream = open_record_stream();
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_nested_sweep(target, &config, group->first_offset,
                                                group->last_offset, stream, record_nested_case,
                                                &log, &totals));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    TEST_ASSERT_FALSE(log.overflowed);
    TEST_ASSERT_EQUAL_UINT64(GROUP_CUT_COUNT, totals.first_level_cuts);
    TEST_ASSERT_EQUAL_UINT64(GROUP_CUT_COUNT, log.cut_count);
    const uint64_t base_operation_count = log.cuts[0].cut_operation_index - group->first_offset;
    for (size_t index = 0U; index < log.cut_count; ++index) {
        const uint64_t offset = group->first_offset + index;
        TEST_ASSERT_EQUAL_UINT64(base_operation_count + offset,
                                 log.cuts[index].cut_operation_index);
        check_cut_against_replays(campaign, offset, &log.cuts[index]);
    }
}

static void test_snapshot_sweep_states_match_replays_from_start(void)
{
    const struct scan_target *target = flashdb_scan_target();
    struct scan_campaign campaign = {0};
    build_campaign(target, &campaign);
    for (size_t index = 0U; index < GROUP_COUNT; ++index) {
        check_group(target, &campaign, &cut_groups[index]);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_snapshot_sweep_states_match_replays_from_start);
    return UNITY_END();
}
