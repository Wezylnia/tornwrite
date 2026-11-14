#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <choice/choice.h>
#include <flashdb_kv/scan_target.h>
#include <scan/nested_sweep.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "scan_internal.h"

/* The sweep of a small FlashDB configuration with no preload: the first offsets of its update,
 * with every nested cut of each recovery mount. The from-start reference of each nested case
 * replays the first-level cut from the start of a new device, so it shares no state with the
 * sweep's snapshot path. */

#define SWEEP_SEED          UINT64_C(0x20261018)
#define SWEEP_SECTOR_BYTES  4096U
#define SWEEP_SECTOR_COUNT  16U
#define SWEEP_FIRST_OFFSET  1U
#define SWEEP_LAST_OFFSET   4U
#define EXPECTED_LINE_BYTES 1024U
#define HOOK_CAPACITY       2048U

struct hook_entry {
    uint64_t cut_operation_index;
    uint64_t nested_cut_index;
    const char *violation_rule;
    const char *details;
};

struct hook_log {
    struct hook_entry entries[HOOK_CAPACITY];
    size_t count;
    bool overflowed;
};

static const struct scan_config config = {
    .flash_geometry = {.sector_size_bytes = SWEEP_SECTOR_BYTES,
                       .sector_count = SWEEP_SECTOR_COUNT,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = SWEEP_SEED,
    .preload_before_update = false,
    .resident_keys = false};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Opens the stream that a test writes its records to. */
static FILE *open_record_stream(void)
{
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    return stream;
}

/* Appends one nested case to `log`, and marks the log as overflowed when it is full. */
static void append_entry(struct hook_log *log, uint64_t cut_operation_index,
                         uint64_t nested_cut_index, const char *violation_rule, const char *details)
{
    if (log->count == HOOK_CAPACITY) {
        log->overflowed = true;
        return;
    }
    log->entries[log->count] =
        (struct hook_entry){cut_operation_index, nested_cut_index, violation_rule, details};
    log->count++;
}

/* The hook of the sweep: it records each nested case that the sweep reports. */
static void log_nested_case(void *context, uint64_t cut_operation_index, uint64_t nested_cut_index,
                            const char *violation_rule, const char *details)
{
    append_entry(context, cut_operation_index, nested_cut_index, violation_rule, details);
}

/* Checks that `stream` holds exactly `expected`, then closes it. */
static void expect_stream_text(FILE *stream, const char *expected)
{
    char actual[EXPECTED_LINE_BYTES] = {0};
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    const size_t read_count = fread(actual, 1U, sizeof(actual) - 1U, stream);
    TEST_ASSERT_EQUAL_UINT(strlen(expected), read_count);
    TEST_ASSERT_EQUAL_STRING(expected, actual);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_summary_record_writes_one_exact_line(void)
{
    const struct scan_nested_sweep_summary summary = {.library = "flashdb",
                                                      .workload_seed = 12U,
                                                      .cut_operation_index = 100U,
                                                      .recovery_operation_count = 3U,
                                                      .nested_case_count = 3U,
                                                      .violation_count = 1U};
    FILE *stream = open_record_stream();

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_nested_sweep_summary_write(stream, &summary));
    expect_stream_text(stream,
                       "{\"schema_version\":1,\"record_type\":\"scan_nested_sweep_summary\","
                       "\"library\":\"flashdb\",\"workload_seed\":12,\"cut_operation_index\":100,"
                       "\"recovery_operation_count\":3,\"nested_case_count\":3,"
                       "\"violation_count\":1}\n");
}

static void test_violation_record_writes_one_exact_line(void)
{
    const struct scan_nested_violation violation = {
        .library = "flashdb",
        .workload_seed = 12U,
        .cut_operation_index = 100U,
        .nested_cut_operation_index = 103U,
        .violation_rule = "recovered_state",
        .details = "recovered state after a nested cut is neither complete update state"};
    FILE *stream = open_record_stream();

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_nested_violation_write(stream, &violation));
    expect_stream_text(
        stream, "{\"schema_version\":1,\"record_type\":\"scan_nested_violation\","
                "\"library\":\"flashdb\",\"workload_seed\":12,\"cut_operation_index\":100,"
                "\"nested_cut_operation_index\":103,\"violation_rule\":\"recovered_state\","
                "\"details\":\"recovered state after a nested cut is neither complete update "
                "state\"}\n");
}

static void test_sweep_rejects_offset_zero_and_an_empty_range(void)
{
    struct scan_nested_sweep_totals totals = {0};
    FILE *stream = open_record_stream();

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_nested_sweep(flashdb_scan_target(), &config, 0U, 2U, stream, NULL, NULL, &totals));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_nested_sweep(flashdb_scan_target(), &config, 3U, 2U, stream, NULL, NULL, &totals));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A target with a static binding cannot be swept unless it can release the binding: the sweep
 * refuses the copy of the FlashDB target without its suspend and resume members. */
static void test_sweep_refuses_a_static_binding_that_cannot_be_suspended(void)
{
    struct scan_nested_sweep_totals totals = {0};
    struct scan_target unsuspendable = *flashdb_scan_target();
    FILE *stream = open_record_stream();

    TEST_ASSERT_TRUE(unsuspendable.static_binding);
    unsuspendable.suspend = NULL;
    unsuspendable.resume = NULL;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_nested_sweep(&unsuspendable, &config, SWEEP_FIRST_OFFSET,
                                                SWEEP_LAST_OFFSET, stream, NULL, NULL, &totals));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    TEST_ASSERT_EQUAL_UINT64(0U, totals.first_level_cuts);
}

/* Builds the campaign of the configuration, as the sweep does for a case without preload. */
static struct scan_campaign reference_campaign(void)
{
    struct scan_campaign campaign = {0};
    campaign.target = flashdb_scan_target();
    campaign.geometry = config.flash_geometry;
    campaign.erase_starts_with_pre_program = config.erase_starts_with_pre_program;
    campaign.filler_put_count = 0U;
    campaign.preload_before_update = false;
    campaign.resident_keys = false;
    return campaign;
}

/* The operations of the recovery mount of the first-level cut at `offset`, replayed from the start.
 * A mount that fails still has its operations counted. */
static enum scan_status reference_recovery_count(uint64_t offset, uint64_t *count_out)
{
    const uint32_t sequence[2] = {0U, 0U};
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    const struct scan_campaign campaign = reference_campaign();
    struct fsim_stats before = {0U, 0U};
    struct fsim_stats after = {0U, 0U};
    enum scan_status status = choice_create_replay(sequence, 2U, &choices) == CHOICE_STATUS_OK
                                  ? SCAN_STATUS_OK
                                  : SCAN_STATUS_NO_MEMORY;
    if (status == SCAN_STATUS_OK) {
        status = scan_prepare_nested_case(&campaign, SWEEP_SEED, offset, choices, &scan_case);
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_create_adapter(&scan_case, choices);
    }
    if (status == SCAN_STATUS_OK &&
        fsim_device_get_stats(scan_case.device, &before) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        const enum scan_status mount_status = scan_case_mount(&scan_case);
        (void)mount_status;
    }
    if (status == SCAN_STATUS_OK &&
        fsim_device_get_stats(scan_case.device, &after) != FSIM_STATUS_OK) {
        status = SCAN_STATUS_DEVICE_ERROR;
    }
    if (status == SCAN_STATUS_OK) {
        *count_out = after.operation_count - before.operation_count;
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

/* The outcome of one nested case from the start: the first-level cut at `offset` is replayed on a
 * new device, and the first mount is cut at `nested_offset` operations after its adapter. */
static enum scan_status reference_nested_case(uint64_t offset, uint64_t nested_offset,
                                              uint64_t *cut_out, const char **rule_out,
                                              const char **details_out)
{
    const uint32_t sequence[2] = {0U, 0U};
    struct choice_driver *choices = NULL;
    struct scan_case scan_case = {0};
    const struct scan_campaign campaign = reference_campaign();
    enum scan_status status = choice_create_replay(sequence, 2U, &choices) == CHOICE_STATUS_OK
                                  ? SCAN_STATUS_OK
                                  : SCAN_STATUS_NO_MEMORY;
    if (status == SCAN_STATUS_OK) {
        status = scan_prepare_nested_case(&campaign, SWEEP_SEED, offset, choices, &scan_case);
    }
    if (status == SCAN_STATUS_OK) {
        status = scan_check_nested_mount(&scan_case, choices, nested_offset, cut_out, rule_out,
                                         details_out);
    }
    scan_case_destroy(&scan_case);
    choice_driver_destroy(choices);
    return status;
}

/* Appends the from-start outcome of every nested case of the offsets to `expected`, in the order
 * that the sweep reports them. */
static enum scan_status reference_all_cases(struct hook_log *expected)
{
    for (uint64_t offset = SWEEP_FIRST_OFFSET; offset <= SWEEP_LAST_OFFSET; ++offset) {
        uint64_t mount_count = 0U;
        if (reference_recovery_count(offset, &mount_count) != SCAN_STATUS_OK) {
            return SCAN_STATUS_DEVICE_ERROR;
        }
        for (uint64_t nested = 1U; nested <= mount_count; ++nested) {
            uint64_t cut_index = 0U;
            const char *rule = NULL;
            const char *details = NULL;
            if (reference_nested_case(offset, nested, &cut_index, &rule, &details) !=
                SCAN_STATUS_OK) {
                return SCAN_STATUS_DEVICE_ERROR;
            }
            append_entry(expected, offset, cut_index, rule, details);
        }
    }
    return SCAN_STATUS_OK;
}

/* Checks that the sweep's entry equals the from-start entry. */
static void expect_same_entry(const struct hook_entry *expected, const struct hook_entry *actual)
{
    TEST_ASSERT_EQUAL_UINT64(expected->nested_cut_index, actual->nested_cut_index);
    if (expected->violation_rule == NULL) {
        TEST_ASSERT_NULL(actual->violation_rule);
    } else {
        TEST_ASSERT_EQUAL_STRING(expected->violation_rule, actual->violation_rule);
        TEST_ASSERT_EQUAL_STRING(expected->details, actual->details);
    }
}

/* The number of entries of `log` that violated a rule. */
static uint64_t count_violations(const struct hook_log *log)
{
    uint64_t violations = 0U;
    for (size_t index = 0U; index < log->count; ++index) {
        if (log->entries[index].violation_rule != NULL) {
            violations++;
        }
    }
    return violations;
}

/* The sweep reports every nested case, in the order of its first-level cut and then its nested
 * cut, and each entry equals the from-start outcome of that case. */
static void test_sweep_outcomes_equal_the_replay_from_start(void)
{
    static struct hook_log expected = {0};
    static struct hook_log actual = {0};
    struct scan_nested_sweep_totals totals = {0};
    FILE *stream = open_record_stream();

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, reference_all_cases(&expected));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_nested_sweep(flashdb_scan_target(), &config, SWEEP_FIRST_OFFSET,
                                                SWEEP_LAST_OFFSET, stream, log_nested_case, &actual,
                                                &totals));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    TEST_ASSERT_FALSE(expected.overflowed);
    TEST_ASSERT_FALSE(actual.overflowed);
    TEST_ASSERT_EQUAL_UINT64(SWEEP_LAST_OFFSET - SWEEP_FIRST_OFFSET + 1U, totals.first_level_cuts);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(expected.count, actual.count,
                                     "the sweep reported a different number of nested cases");
    for (size_t index = 0U; index < expected.count; ++index) {
        expect_same_entry(&expected.entries[index], &actual.entries[index]);
    }
    TEST_ASSERT_EQUAL_UINT64(expected.count, totals.nested_cases);
    TEST_ASSERT_EQUAL_UINT64(count_violations(&expected), totals.violations);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_summary_record_writes_one_exact_line);
    RUN_TEST(test_violation_record_writes_one_exact_line);
    RUN_TEST(test_sweep_rejects_offset_zero_and_an_empty_range);
    RUN_TEST(test_sweep_refuses_a_static_binding_that_cannot_be_suspended);
    RUN_TEST(test_sweep_outcomes_equal_the_replay_from_start);
    return UNITY_END();
}
