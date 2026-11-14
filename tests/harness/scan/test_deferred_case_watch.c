/* Statuses that no test returns: NO_MEMORY and DEVICE_ERROR, as for scan_run_deferred_case: they
 * come from host allocations and from a device that the module created itself, and attaching the
 * watch's observer to that device fails only for a NULL device. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <unity.h>

/* The watch of a deferred run, on the configuration of test_deferred_case.c: littlefs on 8 sectors
 * of 256 bytes, read and programmed 16 bytes at a time, with the workload seed 0x20261018. The
 * update starts after 29 operations. Its first program is operation 33, 32 bytes at address 480
 * of sector 1, and its next is operation 193. With a prefix driver of no values every choice of
 * the run is 0, and the torn program at 33 completes the 1 unit that its seeded driver draws (the
 * eager record of that cut starts with 1): bytes 480 to 495 are programmed, and the bits of bytes
 * 496 to 511 that the program clears stay deferred.
 *
 * Instance 1 formats the flash and runs the update until the cut. Instance 2 mounts the flash
 * after the cut and is checked; the checkpoint follows its destruction. Instance 3 is the second
 * cold mount, which also takes the write probe: 31 operations after the checkpoint
 * (test_continued_run_makes_operations_after_its_checkpoint). */

static const struct scan_config deferred_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

#define FIRST_PROGRAM    33U
#define LATER_PROGRAM    193U
#define PROGRAM_ADDRESS  480U
#define PROGRAM_BYTES    32U
#define INSTANCE_SLOTS   4U
#define AFTER_CHECKPOINT 31U

void setUp(void)
{
}

void tearDown(void)
{
}

/* What a watch saw: the operations of each instance, the index at the checkpoint call, and the
 * state of the 32 bytes of the first program after the operation `sample_index`. */
struct watch_record {
    uint64_t last_index;
    size_t out_of_order;
    uint64_t first_index[INSTANCE_SLOTS];
    uint64_t final_index[INSTANCE_SLOTS];
    uint64_t count[INSTANCE_SLOTS];
    size_t other_instances;
    uint64_t checkpoint_index;
    uint32_t checkpoint_calls;
    uint64_t sample_index;
    enum fsim_trace_operation sample_operation;
    uint64_t sample_address;
    uint64_t sample_length;
    struct fsim_byte_state bytes[PROGRAM_BYTES];
};

static void copy_program_bytes(const struct fsim_device *device, struct watch_record *record)
{
    for (size_t index = 0U; index < PROGRAM_BYTES; ++index) {
        TEST_ASSERT_EQUAL_INT(
            FSIM_STATUS_OK,
            fsim_device_get_byte_state(device, PROGRAM_ADDRESS + index, &record->bytes[index]));
    }
}

static void record_operation(void *context, const struct fsim_device *device,
                             uint64_t operation_index, enum fsim_trace_operation operation,
                             uint64_t address_bytes, uint64_t length_bytes, uint32_t instance)
{
    struct watch_record *record = context;

    if (operation_index != record->last_index + 1U) {
        ++record->out_of_order;
    }
    record->last_index = operation_index;
    if (instance >= INSTANCE_SLOTS) {
        ++record->other_instances;
    } else {
        if (record->count[instance] == 0U) {
            record->first_index[instance] = operation_index;
        }
        record->final_index[instance] = operation_index;
        ++record->count[instance];
    }
    if (operation_index == record->sample_index) {
        record->sample_operation = operation;
        record->sample_address = address_bytes;
        record->sample_length = length_bytes;
        copy_program_bytes(device, record);
    }
}

static bool record_checkpoint(void *context, uint64_t flash_digest, uint64_t first_values_digest,
                              const uint8_t *value, size_t value_length, bool present)
{
    struct watch_record *record = context;

    (void)flash_digest;
    (void)first_values_digest;
    (void)value;
    (void)value_length;
    (void)present;
    record->checkpoint_index = record->last_index;
    ++record->checkpoint_calls;
    return true;
}

/* Runs the watched deferred case at `cut` with a prefix driver of no values, a checkpoint that
 * continues, and the bytes of the first program copied after the operation `sample_index`. */
static void run_watched(uint64_t cut, uint64_t sample_index, struct watch_record *record,
                        struct scan_deferred_result *result)
{
    const struct scan_operation_watch watch = {.operation = record_operation, .context = record};
    const struct scan_checkpoint checkpoint = {.continue_case = record_checkpoint,
                                               .context = record};
    const struct scan_preload_plan plan = {true, 0U};
    struct choice_driver *choices = NULL;

    memset(record, 0, sizeof(*record));
    record->sample_index = sample_index;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_deferred_case_watched(
                                              littlefs_scan_target(), &deferred_config, &plan, cut,
                                              0U, choices, &checkpoint, &watch, result));
    choice_driver_destroy(choices);
}

static void test_watch_reports_each_operation_once_with_the_instance_that_made_it(void)
{
    struct watch_record record;
    struct scan_deferred_result result = {0};

    run_watched(FIRST_PROGRAM, 0U, &record, &result);
    TEST_ASSERT_EQUAL_UINT(0U, record.out_of_order);
    TEST_ASSERT_EQUAL_UINT(0U, record.other_instances);
    TEST_ASSERT_EQUAL_UINT64(0U, record.count[0]);
    TEST_ASSERT_EQUAL_UINT64(1U, record.first_index[1]);
    TEST_ASSERT_EQUAL_UINT64(FIRST_PROGRAM, record.final_index[1]);
    TEST_ASSERT_EQUAL_UINT64(FIRST_PROGRAM, record.count[1]);
    TEST_ASSERT_EQUAL_UINT32(1U, record.checkpoint_calls);
    TEST_ASSERT_EQUAL_UINT64(FIRST_PROGRAM + 1U, record.first_index[2]);
    TEST_ASSERT_EQUAL_UINT64(record.checkpoint_index, record.final_index[2]);
    TEST_ASSERT_EQUAL_UINT64(record.checkpoint_index - FIRST_PROGRAM, record.count[2]);
    TEST_ASSERT_EQUAL_UINT64(record.checkpoint_index + 1U, record.first_index[3]);
    TEST_ASSERT_EQUAL_UINT64(record.checkpoint_index + AFTER_CHECKPOINT, record.final_index[3]);
    TEST_ASSERT_EQUAL_UINT64(AFTER_CHECKPOINT, record.count[3]);
    TEST_ASSERT_EQUAL_UINT64(AFTER_CHECKPOINT, result.operations_after_checkpoint);
    TEST_ASSERT_EQUAL_UINT64(record.final_index[3], record.last_index);
}

/* The run cut at the later program 193 completes operation 33, so the bytes after it hold what
 * the update programs there: the reference. In the run cut at 33, the watch sees, after the torn
 * program, the completed unit's bytes as the reference and the interrupted unit's bytes still
 * erased, with their deferred bits the reference clears: 0xFF & ~reference. */
static void test_watch_device_shows_the_bytes_of_the_torn_program_after_it(void)
{
    struct watch_record reference;
    struct watch_record torn;
    struct scan_deferred_result result = {0};

    run_watched(LATER_PROGRAM, FIRST_PROGRAM, &reference, &result);
    run_watched(FIRST_PROGRAM, FIRST_PROGRAM, &torn, &result);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_PROGRAM, torn.sample_operation);
    TEST_ASSERT_EQUAL_UINT64(PROGRAM_ADDRESS, torn.sample_address);
    TEST_ASSERT_EQUAL_UINT64(PROGRAM_BYTES, torn.sample_length);
    for (size_t index = 0U; index < PROGRAM_BYTES; ++index) {
        const uint8_t programmed = reference.bytes[index].stored_value;
        const bool interrupted = index >= PROGRAM_BYTES / 2U;
        char message[64];
        (void)snprintf(message, sizeof(message), "byte %u", (unsigned)(PROGRAM_ADDRESS + index));
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(interrupted ? 0xFFU : programmed,
                                       torn.bytes[index].stored_value, message);
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(interrupted ? (uint8_t)~programmed : 0x00U,
                                       torn.bytes[index].deferred_mask, message);
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x00U, torn.bytes[index].unstable_mask, message);
    }
}

/* Checks the result of the run cut at 33 with no choice values: no violation, the pass details of
 * an interrupted update, not stopped, 1 completed unit and 31 operations after the checkpoint. */
static void expect_pass_of_the_first_program_cut(const struct scan_deferred_result *result)
{
    TEST_ASSERT_NULL(result->violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", result->details);
    TEST_ASSERT_FALSE(result->stopped);
    TEST_ASSERT_FALSE(result->choices_exhausted);
    TEST_ASSERT_EQUAL_UINT64(1U, result->completed_unit_count);
    TEST_ASSERT_EQUAL_UINT64(AFTER_CHECKPOINT, result->operations_after_checkpoint);
}

/* The same run with and without a watch gives the same result. */
static void test_watched_and_unwatched_runs_give_the_same_result(void)
{
    struct watch_record record;
    struct watch_record unwatched_checkpoint;
    struct scan_deferred_result watched = {0};
    struct scan_deferred_result unwatched = {0};
    const struct scan_checkpoint checkpoint = {.continue_case = record_checkpoint,
                                               .context = &unwatched_checkpoint};
    const struct scan_preload_plan plan = {true, 0U};
    struct choice_driver *choices = NULL;

    memset(&unwatched_checkpoint, 0, sizeof(unwatched_checkpoint));
    run_watched(FIRST_PROGRAM, 0U, &record, &watched);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_run_deferred_case_watched(littlefs_scan_target(), &deferred_config,
                                                         &plan, FIRST_PROGRAM, 0U, choices,
                                                         &checkpoint, NULL, &unwatched));
    choice_driver_destroy(choices);
    expect_pass_of_the_first_program_cut(&watched);
    expect_pass_of_the_first_program_cut(&unwatched);
}

/* A watch without an operation function, and an index that is not a program operation of the
 * update (105 is its erase), are refused before any flash operation. */
static void test_watched_run_refuses_a_watch_without_a_function_and_a_non_program_index(void)
{
    struct watch_record record;
    const struct scan_operation_watch empty = {.operation = NULL, .context = &record};
    const struct scan_operation_watch watch = {.operation = record_operation, .context = &record};
    const struct scan_preload_plan plan = {true, 0U};
    struct scan_deferred_result result = {"rule", "details", true, true, 7U, 7U, 7U};
    struct choice_driver *choices = NULL;

    memset(&record, 0, sizeof(record));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_deferred_case_watched(littlefs_scan_target(), &deferred_config,
                                                         &plan, FIRST_PROGRAM, 0U, choices, NULL,
                                                         &empty, &result));
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_FALSE(result.stopped);
    TEST_ASSERT_EQUAL_UINT64(0U, result.completed_unit_count);
    TEST_ASSERT_EQUAL_UINT64(0U, result.settled_byte_count);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_run_deferred_case_watched(littlefs_scan_target(), &deferred_config,
                                                         &plan, 105U, 0U, choices, NULL, &watch,
                                                         &result));
    TEST_ASSERT_EQUAL_UINT64(0U, record.last_index);
    choice_driver_destroy(choices);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_watch_reports_each_operation_once_with_the_instance_that_made_it);
    RUN_TEST(test_watch_device_shows_the_bytes_of_the_torn_program_after_it);
    RUN_TEST(test_watched_and_unwatched_runs_give_the_same_result);
    RUN_TEST(test_watched_run_refuses_a_watch_without_a_function_and_a_non_program_index);
    return UNITY_END();
}
