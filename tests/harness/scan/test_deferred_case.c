/* Statuses that no test returns: NO_MEMORY, from the host allocations of the choice driver, the
 * measurement and the program list. DEVICE_ERROR, from arming the torn program and from reading the
 * statistics of the device, acts on a device the module created itself, and no test reaches it. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "scan_internal.h"
#include "stream_checks.h"

/* The layout and seed of the deferred checks. The trace of its uninterrupted update holds the
 * operations 30 to 217 of the flash: 29 operations come before it, and it makes 188. Three of them
 * are programs: operation 33 at address 480 of sector 1, then 193 at address 0 and 216 at address
 * 144 of sector 0. Operation 105 is its one erase, of sector 0. */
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

static bool record_checkpoint(void *context, uint64_t flash_digest, uint64_t first_values_digest,
                              const uint8_t *value, size_t value_length, bool present)
{
    struct checkpoint_record *record = context;
    (void)first_values_digest;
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
    *trace = (struct scan_update_trace){NULL, 0U, 0U, false, 0U, false};
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_measure_update(&campaign, deferred_config.workload_seed, trace));
}

static void test_lists_the_program_operations_in_update_order(void)
{
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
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
    TEST_ASSERT_EQUAL_UINT(3U, count);
    TEST_ASSERT_EQUAL_UINT(expected_count, count);
    for (size_t index = 0U; index < trace.count; ++index) {
        if (trace.operations[index].kind == FSIM_TRACE_OPERATION_PROGRAM) {
            TEST_ASSERT_EQUAL_UINT64(trace.base_operation_count + index + 1U, indices[next]);
            ++next;
        }
    }
    TEST_ASSERT_EQUAL_UINT64(33U, indices[0]);
    TEST_ASSERT_EQUAL_UINT64(193U, indices[1]);
    TEST_ASSERT_EQUAL_UINT64(216U, indices[2]);
    free(indices);
    free(trace.operations);
}

/* Operation 105 is the update's erase, and 218 is the first operation after the update. */
static void test_rejects_an_index_that_is_not_a_program_operation(void)
{
    struct scan_update_trace trace = {NULL, 0U, 0U, false, 0U, false};
    struct scan_deferred_result result = {0};
    struct choice_driver *choices = NULL;

    measure_update(&trace);
    TEST_ASSERT_EQUAL_UINT64(29U, trace.base_operation_count);
    TEST_ASSERT_EQUAL_UINT(188U, trace.count);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_ERASE, trace.operations[105U - 29U - 1U].kind);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_deferred_case(littlefs_scan_target(), &deferred_config, 105U, 0U,
                                                 choices, NULL, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_deferred_case(littlefs_scan_target(), &deferred_config, 218U, 0U,
                                                 choices, NULL, &result));
    choice_driver_destroy(choices);
    free(trace.operations);
}

static void test_a_clean_run_reports_no_violation(void)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    struct choice_driver *choices = NULL;
    struct scan_deferred_result result = {NULL, NULL, true, true, 0U, 0U, 0U};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(littlefs_scan_target(), &deferred_config, &indices, &count));
    TEST_ASSERT_EQUAL_UINT(3U, count);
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
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(littlefs_scan_target(), &deferred_config, &indices, &count));
    TEST_ASSERT_EQUAL_UINT(3U, count);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(littlefs_scan_target(), &deferred_config,
                                                 indices[0], 0U, choices, &checkpoint, &result));
    TEST_ASSERT_EQUAL_UINT32(1U, record.calls);
    TEST_ASSERT_TRUE(result.stopped);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_NULL(result.details);
    TEST_ASSERT_EQUAL_UINT64(0U, result.operations_after_checkpoint);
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
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(littlefs_scan_target(), &deferred_config, &indices, &count));
    TEST_ASSERT_EQUAL_UINT(3U, count);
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
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(littlefs_scan_target(), &deferred_config, &indices, &count));
    TEST_ASSERT_EQUAL_UINT(3U, count);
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

/* Runs the deferred case at `operation_index` with a replay driver that has no values, and checks
 * that the run runs out of choices and reports no violation. */
static void expect_run_out_of_choices(uint64_t operation_index)
{
    struct choice_driver *choices = NULL;
    struct scan_deferred_result result = {0};
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(littlefs_scan_target(), &deferred_config,
                                                 operation_index, 0U, choices, NULL, &result));
    choice_driver_destroy(choices);
    TEST_ASSERT_TRUE(result.choices_exhausted);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_NULL(result.details);
}

/* Each of the three cuts leaves deferred bits in the program unit it interrupts, and the recovery
 * mount reads that unit, so the first state draw of each run finds no value. */
static void test_exhausted_choices_are_reported_without_a_violation(void)
{
    expect_run_out_of_choices(33U);
    expect_run_out_of_choices(193U);
    expect_run_out_of_choices(216U);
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

static void test_continued_run_makes_operations_after_its_checkpoint(void)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    struct choice_driver *choices = NULL;
    struct checkpoint_record record = {0U, false, false, 0U, 0U};
    const struct scan_checkpoint checkpoint = {.continue_case = record_checkpoint,
                                               .context = &record};
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(littlefs_scan_target(), &deferred_config, &indices, &count));
    TEST_ASSERT_EQUAL_UINT(3U, count);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case(littlefs_scan_target(), &deferred_config,
                                                 indices[0], 0U, choices, &checkpoint, &result));
    TEST_ASSERT_EQUAL_UINT32(1U, record.calls);
    TEST_ASSERT_FALSE(result.stopped);
    /* The cut at operation 33 tears the update's first program, at address 480 of sector 1, with
     * one of its units completed (see the eager record of that cut below). After the checkpoint the
     * run makes its second cold mount and its write probe, 31 flash operations in all. */
    TEST_ASSERT_EQUAL_UINT64(31U, result.operations_after_checkpoint);
    choice_driver_destroy(choices);
    free(indices);
}

/* The end of every eager torn-program record of the deferred configuration: none of its cuts
 * violates a rule. */
#define EAGER_RECORD_END                                                                           \
    "],\"violation_rule\":null,\"details\":\"recovered state matches a complete update state\"}\n"

/* Checks the one eager torn-program record that the campaign writes for the program at `offset`
 * past the 29 operations before the update: its text starts with `expected_start`, which runs to
 * the first choice of its sequence, and ends with EAGER_RECORD_END. */
static void expect_eager_record(uint64_t offset, const char *expected_start)
{
    const struct scan_campaign campaign = {.target = littlefs_scan_target(),
                                           .geometry = deferred_config.flash_geometry};
    struct scan_summary summary = {0};
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the eager record cannot be written to a temporary file");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_torn_program_target(&campaign, stream, deferred_config.workload_seed,
                                                   offset, &summary));
    TEST_ASSERT_EQUAL_UINT64(1U, stream_count_lines(stream));
    char *text = stream_copy(stream);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    const size_t length = strlen(text);
    const size_t start_length = strlen(expected_start);
    const size_t end_length = strlen(EAGER_RECORD_END);
    if (length < start_length + end_length) {
        TEST_FAIL_MESSAGE("the eager record is shorter than its pinned start and end");
    }
    TEST_ASSERT_EQUAL_STRING_LEN(expected_start, text, start_length);
    TEST_ASSERT_EQUAL_STRING(EAGER_RECORD_END, &text[length - end_length]);
    free(text);
}

/* The start of the eager torn-program record of the cut `cut`, up to the opening bracket of its
 * choice sequence. */
#define EAGER_RECORD_START(cut)                                                                    \
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"library\":\"littlefs\","              \
    "\"workload_seed\":539365400,\"cut_operation_index\":" cut                                     \
    ",\"fault_model\":\"torn_program\","                                                           \
    "\"choice_sequence\":["

/* The deferred run of each program target completes as many units as the eager torn-program case
 * of the same cut: both draw that count first, from the random driver seeded with the workload
 * seed plus the cut's offset past the 29 operations before the update (4, 164 and 187). The eager
 * records start their choice sequences with 1, 4 and 0, and the deferred runs complete 1, 4 and 0
 * units. */
static void test_completed_units_match_the_eager_torn_program_record(void)
{
    static const uint64_t cuts[3] = {33U, 193U, 216U};
    static const uint64_t completed_units[3] = {1U, 4U, 0U};
    static const char *const record_starts[3] = {
        EAGER_RECORD_START("33") "1,",
        EAGER_RECORD_START("193") "4,",
        EAGER_RECORD_START("216") "0,",
    };

    for (size_t target = 0U; target < 3U; ++target) {
        struct choice_driver *choices = NULL;
        struct scan_deferred_result result = {0};
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                              scan_run_deferred_case(littlefs_scan_target(), &deferred_config,
                                                     cuts[target], 0U, choices, NULL, &result));
        choice_driver_destroy(choices);
        TEST_ASSERT_EQUAL_UINT64(completed_units[target], result.completed_unit_count);
        TEST_ASSERT_NULL(result.violation_rule);
        TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", result.details);
        expect_eager_record(cuts[target] - 29U, record_starts[target]);
    }
}

/* Runs the deferred case at operation 193 with a prefix driver of the one value `first_choice`,
 * under `config`, and stores its result in `result_out`. Returns the status of the run. */
static enum scan_status run_with_first_choice(const struct scan_config *config,
                                              uint32_t first_choice,
                                              struct scan_deferred_result *result_out)
{
    struct choice_driver *choices = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(&first_choice, 1U, &choices));
    const enum scan_status status =
        scan_run_deferred_case(littlefs_scan_target(), config, 193U, 0U, choices, NULL, result_out);
    choice_driver_destroy(choices);
    return status;
}

/* With the completed units chosen, the first choice of the case is the count. The program at
 * operation 193 writes 144 bytes at address 0 of sector 0, nine units of 16 bytes, so the counts
 * run from 0 to 8. Every later choice of the prefix driver is 0, so the deferred bits of the
 * interrupted unit keep their erased value, and LittleFS recovers the old value. */
static void test_chosen_completed_units_take_the_first_choice_from_zero_to_the_largest(void)
{
    static const uint32_t counts[3] = {0U, 1U, 8U};
    struct scan_config config = deferred_config;
    config.choose_completed_units = true;

    for (size_t index = 0U; index < 3U; ++index) {
        struct scan_deferred_result result = {0};
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                              run_with_first_choice(&config, counts[index], &result));
        TEST_ASSERT_EQUAL_UINT64(counts[index], result.completed_unit_count);
        TEST_ASSERT_NULL(result.violation_rule);
        TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", result.details);
        TEST_ASSERT_FALSE(result.choices_exhausted);
    }
}

/* A count of 9 is one past the largest count of the nine-unit program. The driver refuses it, the
 * simulator makes no cut, and the case refuses the run and clears its result. */
static void test_chosen_completed_units_refuse_a_count_one_past_the_largest(void)
{
    struct scan_config config = deferred_config;
    config.choose_completed_units = true;
    struct scan_deferred_result result = {"rule", "details", true, true, 77U, 88U, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          run_with_first_choice(&config, 9U, &result));
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_NULL(result.details);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_EQUAL_UINT64(0U, result.completed_unit_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.operations_after_checkpoint);
}

/* With the completed units chosen and no choices to replay, the count is the first choice that runs
 * out, so the run reports exhausted choices with no completed unit and no violation. */
static void test_chosen_completed_units_with_no_choices_report_exhausted_choices(void)
{
    struct scan_config config = deferred_config;
    config.choose_completed_units = true;
    struct choice_driver *choices = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_deferred_case(littlefs_scan_target(), &config,
                                                                 193U, 0U, choices, NULL, &result));
    choice_driver_destroy(choices);
    TEST_ASSERT_TRUE(result.choices_exhausted);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_EQUAL_UINT64(0U, result.completed_unit_count);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_NULL(result.details);
}

/* Counts the create and format calls that the wrapped target receives, and fails the call whose
 * number is `failing_call_number`. Zero fails no call. */
static unsigned target_call_count;
static unsigned failing_call_number;

static void arm_failing_call(unsigned call_number)
{
    target_call_count = 0U;
    failing_call_number = call_number;
}

/* The wrapper forwards every other call to the LittleFS target. */
static bool failing_supports_geometry(const struct fsim_geometry *geometry)
{
    return littlefs_scan_target()->supports_geometry(geometry);
}

static enum scan_status failing_create(struct fsim_device *device, void **adapter_out)
{
    ++target_call_count;
    if (target_call_count == failing_call_number) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return littlefs_scan_target()->create(device, adapter_out);
}

static void failing_destroy(void *adapter)
{
    littlefs_scan_target()->destroy(adapter);
}

static enum scan_status failing_format_and_mount(void *adapter)
{
    ++target_call_count;
    if (target_call_count == failing_call_number) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    return littlefs_scan_target()->format_and_mount(adapter);
}

static enum scan_status failing_mount(void *adapter)
{
    return littlefs_scan_target()->mount(adapter);
}

static struct kv_store failing_as_store(void *adapter)
{
    return littlefs_scan_target()->as_store(adapter);
}

static const struct scan_target failing_target = {
    .name = "littlefs",
    .supports_geometry = failing_supports_geometry,
    .create = failing_create,
    .destroy = failing_destroy,
    .format_and_mount = failing_format_and_mount,
    .mount = failing_mount,
    .as_store = failing_as_store,
};

/* The program list and the deferred run refuse NULL arguments before they touch the flash. */
static void test_list_and_deferred_refuse_null_arguments(void)
{
    uint64_t *indices = NULL;
    size_t count = 0U;
    struct choice_driver *choices = NULL;
    struct scan_deferred_result result = {0};

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_list_program_targets(littlefs_scan_target(), &deferred_config, NULL, &count));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_list_program_targets(littlefs_scan_target(), &deferred_config, &indices, NULL));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_list_program_targets(NULL, &deferred_config, &indices, &count));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_list_program_targets(littlefs_scan_target(), NULL, &indices, &count));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_deferred_case(NULL, &deferred_config, 1U, 0U, choices, NULL, &result));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_run_deferred_case(littlefs_scan_target(), NULL, 1U, 0U, choices, NULL, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_deferred_case(littlefs_scan_target(), &deferred_config, 1U, 0U,
                                                 NULL, NULL, &result));
    choice_driver_destroy(choices);
}

/* A geometry with one sector is below the two sectors that the LittleFS target supports, so the
 * program list and the deferred run refuse it. */
static void test_list_and_deferred_refuse_a_geometry_with_one_sector(void)
{
    struct scan_config one_sector = deferred_config;
    uint64_t *indices = NULL;
    size_t count = 0U;
    struct choice_driver *choices = NULL;
    struct scan_deferred_result result = {0};

    one_sector.flash_geometry.sector_count = 1U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_list_program_targets(littlefs_scan_target(), &one_sector, &indices, &count));
    TEST_ASSERT_NULL(indices);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_deferred_case(littlefs_scan_target(), &one_sector, 1U, 0U,
                                                 choices, NULL, &result));
    choice_driver_destroy(choices);
}

/* A sector size whose bit count does not fit in size_t is refused. The two sizes are the largest
 * that the first check admits and the first size above it, which the second check refuses. The
 * read and program units are 1, so that the geometry check admits both sizes. */
static void test_list_refuses_sector_sizes_whose_bit_count_overflows(void)
{
    struct scan_config config = deferred_config;
    uint64_t *indices = NULL;
    size_t count = 0U;
    const size_t largest_byte_count = SIZE_MAX / 8U;

    config.flash_geometry.read_unit_bytes = 1U;
    config.flash_geometry.program_unit_bytes = 1U;
    config.flash_geometry.sector_size_bytes = largest_byte_count;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_list_program_targets(littlefs_scan_target(), &config, &indices, &count));
    config.flash_geometry.sector_size_bytes = largest_byte_count + 1U;
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_INVALID_ARGUMENT,
        scan_list_program_targets(littlefs_scan_target(), &config, &indices, &count));
    TEST_ASSERT_NULL(indices);
}

/* A failed create or format call of the target makes the program list fail with DEVICE_ERROR. The
 * measurement makes each of these calls once, so the first two calls are the ones that can fail. */
static void test_list_reports_a_failed_target_call_as_device_error(void)
{
    for (unsigned call_number = 1U; call_number <= 2U; ++call_number) {
        uint64_t *indices = NULL;
        size_t count = 0U;
        arm_failing_call(call_number);
        TEST_ASSERT_EQUAL_INT(
            SCAN_STATUS_DEVICE_ERROR,
            scan_list_program_targets(&failing_target, &deferred_config, &indices, &count));
        TEST_ASSERT_EQUAL_UINT(call_number, target_call_count);
        TEST_ASSERT_NULL(indices);
        TEST_ASSERT_EQUAL_UINT(0U, count);
    }
    arm_failing_call(0U);
}

/* A failed create or format call of the target makes the deferred run fail with DEVICE_ERROR. The
 * measurement makes the first two calls and the run makes the next two. */
static void test_deferred_case_reports_a_failed_target_call_as_device_error(void)
{
    uint64_t *indices = NULL;
    size_t count = 0U;

    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_list_program_targets(littlefs_scan_target(), &deferred_config, &indices, &count));
    TEST_ASSERT_EQUAL_UINT(3U, count);
    for (unsigned call_number = 1U; call_number <= 4U; ++call_number) {
        struct choice_driver *choices = NULL;
        struct scan_deferred_result result = {0};
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
        arm_failing_call(call_number);
        TEST_ASSERT_EQUAL_INT(SCAN_STATUS_DEVICE_ERROR,
                              scan_run_deferred_case(&failing_target, &deferred_config, indices[0],
                                                     0U, choices, NULL, &result));
        TEST_ASSERT_EQUAL_UINT(call_number, target_call_count);
        choice_driver_destroy(choices);
    }
    arm_failing_call(0U);
    free(indices);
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
    RUN_TEST(test_list_and_deferred_refuse_null_arguments);
    RUN_TEST(test_list_and_deferred_refuse_a_geometry_with_one_sector);
    RUN_TEST(test_list_refuses_sector_sizes_whose_bit_count_overflows);
    RUN_TEST(test_list_reports_a_failed_target_call_as_device_error);
    RUN_TEST(test_deferred_case_reports_a_failed_target_call_as_device_error);
    RUN_TEST(test_continued_run_makes_operations_after_its_checkpoint);
    RUN_TEST(test_completed_units_match_the_eager_torn_program_record);
    RUN_TEST(test_chosen_completed_units_take_the_first_choice_from_zero_to_the_largest);
    RUN_TEST(test_chosen_completed_units_refuse_a_count_one_past_the_largest);
    RUN_TEST(test_chosen_completed_units_with_no_choices_report_exhausted_choices);
    return UNITY_END();
}
