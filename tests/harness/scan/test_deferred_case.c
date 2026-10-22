#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include <choice/choice.h>
#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "scan_internal.h"

static const struct scan_config deferred_config = {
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

/* Records the calls that a deferred run makes to its checkpoint. */
struct checkpoint_record {
    uint32_t calls;
    bool stop;
    bool present;
    uint64_t digest;
    size_t value_length;
};

static bool record_checkpoint(void *context, uint64_t flash_digest, const uint8_t *value,
                              size_t value_length, bool present)
{
    struct checkpoint_record *record = context;
    (void)value;
    ++record->calls;
    record->digest = flash_digest;
    record->value_length = value_length;
    record->present = present;
    return !record->stop;
}

/* Measures the uninterrupted update of the deferred configuration. The caller frees the trace. */
static void measure_update(struct scan_update_trace *trace)
{
    const struct scan_campaign campaign = {.target = littlefs_scan_target(),
                                           .geometry = deferred_config.flash_geometry};
    *trace = (struct scan_update_trace){NULL, 0U, 0U, false, 0U};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_measure_update(&campaign, deferred_config.workload_seed, trace));
}

static void test_lists_the_program_operations_in_update_order(void)
{
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U};
    uint64_t *indices = NULL;
    size_t count = 0U;
    size_t expected_count = 0U;
    size_t next = 0U;

    measure_update(&trace);
    for (size_t index = 0U; index < trace.count; ++index) {
        if (trace.operations[index].kind == FSIM_TRACE_OPERATION_PROGRAM) {
            ++expected_count;
        }
    }
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(littlefs_scan_target(), &deferred_config, &indices, &count));
    TEST_ASSERT_TRUE(count > 0U);
    TEST_ASSERT_EQUAL_UINT(expected_count, count);
    for (size_t index = 0U; index < trace.count; ++index) {
        if (trace.operations[index].kind == FSIM_TRACE_OPERATION_PROGRAM) {
            TEST_ASSERT_EQUAL_UINT64(trace.base_operation_count + index + 1U, indices[next]);
            ++next;
        }
    }
    free(indices);
    free(trace.operations);
}

static void test_rejects_an_index_that_is_not_a_program_operation(void)
{
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U};
    struct scan_deferred_result result = {NULL, NULL, false, false};
    struct choice_driver *choices = NULL;
    uint64_t erase_index = 0U;

    measure_update(&trace);
    for (size_t index = 0U; index < trace.count && erase_index == 0U; ++index) {
        if (trace.operations[index].kind == FSIM_TRACE_OPERATION_ERASE) {
            erase_index = trace.base_operation_count + index + 1U;
        }
    }
    TEST_ASSERT_TRUE(erase_index != 0U);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_deferred_case(littlefs_scan_target(), &deferred_config,
                                                 erase_index, 0U, choices, NULL, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_deferred_case(littlefs_scan_target(), &deferred_config,
                                                 trace.base_operation_count + trace.count + 1U, 0U,
                                                 choices, NULL, &result));
    choice_driver_destroy(choices);
    free(trace.operations);
}

static void test_a_clean_run_reports_no_violation(void)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    struct choice_driver *choices = NULL;
    struct scan_deferred_result result = {NULL, NULL, true, true};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(littlefs_scan_target(), &deferred_config, &indices, &count));
    TEST_ASSERT_TRUE(count > 0U);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(littlefs_scan_target(), &deferred_config,
                                                 indices[0], 0U, choices, NULL, &result));
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    choice_driver_destroy(choices);
    free(indices);
}

static void test_checkpoint_that_stops_ends_the_run_before_the_second_mount(void)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    struct choice_driver *choices = NULL;
    struct checkpoint_record record = {0U, true, false, 0U, 0U};
    const struct scan_checkpoint checkpoint = {.continue_case = record_checkpoint,
                                               .context = &record};
    struct scan_deferred_result result = {NULL, NULL, false, false};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(littlefs_scan_target(), &deferred_config, &indices, &count));
    TEST_ASSERT_TRUE(count > 0U);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(littlefs_scan_target(), &deferred_config,
                                                 indices[0], 0U, choices, &checkpoint, &result));
    TEST_ASSERT_EQUAL_UINT32(1U, record.calls);
    TEST_ASSERT_TRUE(result.stopped);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_NULL(result.details);
    choice_driver_destroy(choices);
    free(indices);
}

static void test_checkpoint_receives_the_flash_digest_and_the_value_of_the_key(void)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    struct choice_driver *choices = NULL;
    struct checkpoint_record record = {0U, false, false, 0U, 0U};
    const struct scan_checkpoint checkpoint = {.continue_case = record_checkpoint,
                                               .context = &record};
    struct scan_deferred_result result = {NULL, NULL, false, false};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(littlefs_scan_target(), &deferred_config, &indices, &count));
    TEST_ASSERT_TRUE(count > 0U);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(littlefs_scan_target(), &deferred_config,
                                                 indices[0], 0U, choices, &checkpoint, &result));
    TEST_ASSERT_EQUAL_UINT32(1U, record.calls);
    TEST_ASSERT_TRUE(record.present);
    TEST_ASSERT_EQUAL_UINT(WL_VALUE_BYTES, record.value_length);
    choice_driver_destroy(choices);
    free(indices);
}

static void test_the_checkpoint_digest_repeats_for_the_same_run(void)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    struct choice_driver *first_choices = NULL;
    struct choice_driver *second_choices = NULL;
    struct checkpoint_record first = {0U, false, false, 0U, 0U};
    struct checkpoint_record second = {0U, false, false, 0U, 0U};
    const struct scan_checkpoint first_checkpoint = {.continue_case = record_checkpoint,
                                                     .context = &first};
    const struct scan_checkpoint second_checkpoint = {.continue_case = record_checkpoint,
                                                      .context = &second};
    struct scan_deferred_result result = {NULL, NULL, false, false};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(littlefs_scan_target(), &deferred_config, &indices, &count));
    TEST_ASSERT_TRUE(count > 0U);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &first_choices));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &second_choices));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, scan_run_deferred_case(littlefs_scan_target(), &deferred_config, indices[0],
                                               0U, first_choices, &first_checkpoint, &result));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK, scan_run_deferred_case(littlefs_scan_target(), &deferred_config, indices[0],
                                               0U, second_choices, &second_checkpoint, &result));
    TEST_ASSERT_EQUAL_UINT64(first.digest, second.digest);
    choice_driver_destroy(second_choices);
    choice_driver_destroy(first_choices);
    free(indices);
}

/* Runs the deferred case at `operation_index` with a replay driver that has no values. Returns true
 * when the run ran out of choices, and then checks that it reports no violation. */
static bool run_out_of_choices(uint64_t operation_index)
{
    struct choice_driver *choices = NULL;
    struct scan_deferred_result result = {NULL, NULL, false, false};
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(littlefs_scan_target(), &deferred_config,
                                                 operation_index, 0U, choices, NULL, &result));
    choice_driver_destroy(choices);
    if (result.choices_exhausted) {
        TEST_ASSERT_NULL(result.violation_rule);
        TEST_ASSERT_NULL(result.details);
    }
    return result.choices_exhausted;
}

static void test_exhausted_choices_are_reported_without_a_violation(void)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    size_t exhausted_runs = 0U;

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(littlefs_scan_target(), &deferred_config, &indices, &count));
    TEST_ASSERT_TRUE(count > 0U);
    for (size_t target = 0U; target < count; ++target) {
        if (run_out_of_choices(indices[target])) {
            ++exhausted_runs;
        }
    }
    TEST_ASSERT_TRUE(exhausted_runs > 0U);
    free(indices);
}

static void test_run_rejects_a_null_result(void)
{
    struct choice_driver *choices = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_deferred_case(littlefs_scan_target(), &deferred_config, 1U, 0U,
                                                 choices, NULL, NULL));
    choice_driver_destroy(choices);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_lists_the_program_operations_in_update_order);
    RUN_TEST(test_rejects_an_index_that_is_not_a_program_operation);
    RUN_TEST(test_a_clean_run_reports_no_violation);
    RUN_TEST(test_checkpoint_that_stops_ends_the_run_before_the_second_mount);
    RUN_TEST(test_checkpoint_receives_the_flash_digest_and_the_value_of_the_key);
    RUN_TEST(test_the_checkpoint_digest_repeats_for_the_same_run);
    RUN_TEST(test_exhausted_choices_are_reported_without_a_violation);
    RUN_TEST(test_run_rejects_a_null_result);
    return UNITY_END();
}
