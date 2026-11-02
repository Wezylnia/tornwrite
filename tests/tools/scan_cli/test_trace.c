#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <littlefs_kv/scan_target.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <scan/workload_sample.h>
#include <spiffs_kv/scan_target.h>
#include <unity.h>

#include "inexact_assertions.h"
#include "scan_cli_trace.h"

/* Statuses that no test returns: NO_MEMORY of scan_cli_trace_begin and of scan_cli_trace_write,
 * which come only from an allocation that fails, and the IO_ERROR of a record that the stream
 * accepts only in part. */

/* One flash_operation record as the writer encodes it. */
#define RECORD(index, operation, address, length, result)                                          \
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":" #index        \
    ",\"operation\":\"" operation "\",\"address_bytes\":" #address ",\"length_bytes\":" #length    \
    ",\"result\":" #result "}\n"

/* A device of four sectors of 16 bytes with byte-sized units. */
static const struct fsim_geometry byte_geometry = {
    .sector_size_bytes = 16U, .sector_count = 4U, .read_unit_bytes = 1U, .program_unit_bytes = 1U};

/* A stand-in for the target that the traced target wraps. It counts the calls that reach it. */
struct fake_adapter {
    int marker;
};

static struct {
    int supports_calls;
    int create_calls;
    int destroy_calls;
    int format_calls;
    int mount_calls;
    int store_calls;
} fake_calls;

static bool fake_supports_geometry(const struct fsim_geometry *geometry)
{
    ++fake_calls.supports_calls;
    return geometry->sector_count == 4U;
}

static enum scan_status fake_create(struct fsim_device *device, void **adapter_out)
{
    struct fake_adapter *adapter = malloc(sizeof(*adapter));
    (void)device;
    if (adapter == NULL) {
        return SCAN_STATUS_NO_MEMORY;
    }
    adapter->marker = 42;
    *adapter_out = adapter;
    ++fake_calls.create_calls;
    return SCAN_STATUS_OK;
}

static void fake_destroy(void *adapter)
{
    ++fake_calls.destroy_calls;
    free(adapter);
}

static enum scan_status fake_format_and_mount(void *adapter)
{
    ++fake_calls.format_calls;
    return ((struct fake_adapter *)adapter)->marker == 42 ? SCAN_STATUS_OK
                                                          : SCAN_STATUS_DEVICE_ERROR;
}

static enum scan_status fake_mount(void *adapter)
{
    ++fake_calls.mount_calls;
    return ((struct fake_adapter *)adapter)->marker == 42 ? SCAN_STATUS_OK
                                                          : SCAN_STATUS_DEVICE_ERROR;
}

static struct kv_store fake_as_store(void *adapter)
{
    struct kv_store store = {0};
    ++fake_calls.store_calls;
    store.context = adapter;
    return store;
}

static const struct scan_target fake_target = {.name = "stand-in",
                                               .supports_geometry = fake_supports_geometry,
                                               .create = fake_create,
                                               .destroy = fake_destroy,
                                               .format_and_mount = fake_format_and_mount,
                                               .mount = fake_mount,
                                               .as_store = fake_as_store};

/* The recorder that the running test began last and has not ended. */
static struct scan_cli_trace *open_trace;

void setUp(void)
{
    memset(&fake_calls, 0, sizeof(fake_calls));
    open_trace = NULL;
}

/* Releases the recorder of a test that failed before it ended it, so that the failure does not
 * keep the static binding from the tests after it. */
void tearDown(void)
{
    scan_cli_trace_end(open_trace);
    open_trace = NULL;
}

static struct fsim_device *create_device(void)
{
    struct fsim_device *device = NULL;
    if (fsim_device_create(&byte_geometry, &fsim_profile_generic_nor, &device) != FSIM_STATUS_OK) {
        TEST_FAIL_MESSAGE("the test device cannot be created");
    }
    return device;
}

/* Begins a recorder on the stand-in target. */
static struct scan_cli_trace *begin_trace(const struct scan_target *target)
{
    struct scan_cli_trace *trace = NULL;
    if (scan_cli_trace_begin(target, &trace) != SCAN_CLI_TRACE_STATUS_OK) {
        TEST_FAIL_MESSAGE("the recorder cannot be started");
    }
    open_trace = trace;
    return trace;
}

/* Ends a recorder of the test. */
static void end_trace(struct scan_cli_trace *trace)
{
    scan_cli_trace_end(trace);
    if (trace == open_trace) {
        open_trace = NULL;
    }
}

/* Creates the stand-in adapter of `device` through the traced target of `trace`. */
static void *create_adapter(const struct scan_cli_trace *trace, struct fsim_device *device)
{
    void *adapter = NULL;
    const struct scan_target *traced = scan_cli_trace_target(trace);
    if (traced->create(device, &adapter) != SCAN_STATUS_OK) {
        TEST_FAIL_MESSAGE("the traced target cannot create its adapter");
    }
    return adapter;
}

/* Destroys an adapter that the traced target of `trace` created. */
static void destroy_adapter(const struct scan_cli_trace *trace, void *adapter)
{
    scan_cli_trace_target(trace)->destroy(adapter);
}

/* Writes the trace of `trace` into `text`, which holds `capacity` bytes. */
static void trace_text(const struct scan_cli_trace *trace, char *text, size_t capacity)
{
    FILE *stream = tmpfile();
    if (stream == NULL || scan_cli_trace_write(trace, stream) != SCAN_CLI_TRACE_STATUS_OK ||
        fflush(stream) != 0 || fseek(stream, 0L, SEEK_SET) != 0) {
        TEST_FAIL_MESSAGE("the trace cannot be written");
    }
    const size_t length = fread(text, 1U, capacity - 1U, stream);
    text[length] = '\0';
    if (fclose(stream) != 0) {
        TEST_FAIL_MESSAGE("the trace stream cannot be closed");
    }
}

static void test_traced_target_forwards_each_call_to_the_target_it_wraps(void)
{
    struct fsim_geometry four_sectors = byte_geometry;
    struct fsim_geometry three_sectors = byte_geometry;
    struct fsim_device *device = create_device();
    struct scan_cli_trace *trace = begin_trace(&fake_target);
    const struct scan_target *traced = scan_cli_trace_target(trace);
    void *adapter = NULL;

    three_sectors.sector_count = 3U;
    TEST_ASSERT_EQUAL_STRING("stand-in", traced->name);
    TEST_ASSERT_TRUE(traced->supports_geometry(&four_sectors));
    TEST_ASSERT_FALSE(traced->supports_geometry(&three_sectors));
    TEST_ASSERT_EQUAL_INT(2, fake_calls.supports_calls);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, traced->create(device, &adapter));
    TEST_ASSERT_EQUAL_INT(1, fake_calls.create_calls);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, traced->format_and_mount(adapter));
    TEST_ASSERT_EQUAL_INT(1, fake_calls.format_calls);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, traced->mount(adapter));
    TEST_ASSERT_EQUAL_INT(1, fake_calls.mount_calls);
    TEST_ASSERT_EQUAL_INT(0, fake_calls.store_calls);
    TEST_ASSERT_NOT_NULL(traced->as_store(adapter).context);
    TEST_ASSERT_EQUAL_INT(1, fake_calls.store_calls);
    traced->destroy(adapter);
    TEST_ASSERT_EQUAL_INT(1, fake_calls.destroy_calls);
    end_trace(trace);
    fsim_device_destroy(device);
}

/* The inner adapter, not the wrapper around it, reaches the wrapped target: its marker 42 is what
 * the stand-in's mount and format check. */
static void test_traced_target_passes_the_inner_adapter_to_the_wrapped_target(void)
{
    struct fsim_device *device = create_device();
    struct scan_cli_trace *trace = begin_trace(&fake_target);
    const struct scan_target *traced = scan_cli_trace_target(trace);
    void *adapter = create_adapter(trace, device);
    const struct kv_store store = traced->as_store(adapter);

    TEST_ASSERT_EQUAL_INT(42, ((const struct fake_adapter *)store.context)->marker);
    traced->destroy(adapter);
    end_trace(trace);
    fsim_device_destroy(device);
}

/* Three operations of one device, hand-derived: a program of 4 bytes at 0, a read of 8 bytes at 4,
 * and the erase of sector 1, which starts at byte 16 and is 16 bytes long. */
static void test_trace_holds_the_operations_of_the_device_in_order(void)
{
    static const char expected[] =
        RECORD(1, "program", 0, 4, 0) RECORD(2, "read", 4, 8, 0) RECORD(3, "erase", 16, 16, 0);
    const uint8_t zeros[4] = {0U, 0U, 0U, 0U};
    uint8_t bytes[8] = {0U};
    char text[1024];
    struct fsim_device *device = create_device();
    struct scan_cli_trace *trace = begin_trace(&fake_target);
    void *adapter = create_adapter(trace, device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, zeros, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 4U, bytes, 8U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 1U));
    trace_text(trace, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING(expected, text);
    destroy_adapter(trace, adapter);
    end_trace(trace);
    fsim_device_destroy(device);
}

/* Operations that fail validation never run and are not recorded: a read past the end and an erase
 * of a sector that does not exist leave only the program. */
static void test_trace_leaves_out_the_operations_that_the_device_refuses(void)
{
    static const char expected[] = RECORD(1, "program", 0, 1, 0);
    const uint8_t zero = 0U;
    uint8_t byte = 0U;
    char text[512];
    struct fsim_device *device = create_device();
    struct scan_cli_trace *trace = begin_trace(&fake_target);
    void *adapter = create_adapter(trace, device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, fsim_read(device, 64U, &byte, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, fsim_erase_sector(device, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, &zero, 1U));
    trace_text(trace, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING(expected, text);
    destroy_adapter(trace, adapter);
    end_trace(trace);
    fsim_device_destroy(device);
}

/* A recorder that has seen no operation writes nothing. */
static void test_trace_of_a_device_without_operations_is_empty(void)
{
    char text[16] = "unwritten";
    struct fsim_device *device = create_device();
    struct scan_cli_trace *trace = begin_trace(&fake_target);
    void *adapter = create_adapter(trace, device);

    trace_text(trace, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("", text);
    destroy_adapter(trace, adapter);
    end_trace(trace);
    fsim_device_destroy(device);
}

/* The program at operation 2 is cut after it completes, the one at operation 4 is torn, and the
 * erase at operation 5 is torn. Each ran, so each is recorded, and each returned the power-cut
 * status, so each is recorded with the result -10. The torn program chooses 0 completed units and
 * then one state, 0, for each of the 8 bits that a zero byte clears; the torn erase chooses one
 * state, 0, for each of the 128 bits of sector 2. */
static void
test_operations_that_a_power_cut_interrupted_are_recorded_with_the_power_cut_result(void)
{
    static const char expected[] = RECORD(1, "program", 0, 4, 0) RECORD(2, "program", 4, 4, -10)
        RECORD(3, "read", 0, 1, 0) RECORD(4, "program", 8, 1, -10) RECORD(5, "erase", 32, 16, -10);
    static const uint32_t phase_after = 1U;
    static const uint32_t torn_program_choices[9] = {0U};
    static const uint32_t torn_erase_choices[128] = {0U};
    const uint8_t zeros[4] = {0U, 0U, 0U, 0U};
    uint8_t byte = 0U;
    char text[1024];
    struct choice_driver *driver = NULL;
    struct fsim_device *device = create_device();
    struct scan_cli_trace *trace = begin_trace(&fake_target);
    void *adapter = create_adapter(trace, device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, zeros, 4U));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(&phase_after, 1U, &driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(device, 2U, driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 4U, zeros, 4U));
    choice_driver_destroy(driver);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, &byte, 1U));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(torn_program_choices, 9U, &driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(device, 4U, driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 8U, zeros, 1U));
    choice_driver_destroy(driver);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(torn_erase_choices, 128U, &driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_erase(device, 5U, 2U, driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, 2U));
    choice_driver_destroy(driver);
    trace_text(trace, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING(expected, text);
    destroy_adapter(trace, adapter);
    end_trace(trace);
    fsim_device_destroy(device);
}

/* A device whose sectors reach their endurance after one erase. The second erase of sector 0 and a
 * later program of that sector fail: each ran and counted, and each returned the operation-failed
 * status, so each is recorded with the result -14. The driver of each failure holds the failing
 * outcome 1 and then, as a prefix driver does, 0 for every later draw: the 128 bits of the erased
 * sector take the state 0, and the program completes 0 units and leaves its byte unchanged. The
 * erase of sector 0 before and the program of sector 1 between them complete, with the result 0. */
static void test_operations_that_a_worn_sector_failed_are_recorded_with_the_failed_result(void)
{
    static const char expected[] = RECORD(1, "erase", 0, 16, 0) RECORD(2, "erase", 0, 16, -14)
        RECORD(3, "program", 16, 1, 0) RECORD(4, "program", 0, 1, -14);
    static const uint32_t failing_outcome[1] = {1U};
    const uint8_t zero = 0U;
    struct fsim_profile profile = fsim_profile_generic_nor;
    struct fsim_device *device = NULL;
    struct choice_driver *driver = NULL;
    char text[1024];

    profile.endurance_erases = 1U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_create(&byte_geometry, &profile, &device));
    struct scan_cli_trace *trace = begin_trace(&fake_target);
    void *adapter = create_adapter(trace, device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(failing_outcome, 1U, &driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, fsim_erase_sector(device, 0U));
    choice_driver_destroy(driver);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 16U, &zero, 1U));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(failing_outcome, 1U, &driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, fsim_program(device, 0U, &zero, 1U));
    choice_driver_destroy(driver);
    trace_text(trace, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING(expected, text);
    destroy_adapter(trace, adapter);
    end_trace(trace);
    fsim_device_destroy(device);
}

/* A clean cut before an operation stops it from running, so it is not recorded and the operation
 * count does not move: the next operation after the reopen is operation 2. */
static void test_a_clean_cut_before_an_operation_leaves_no_record(void)
{
    static const char expected[] = RECORD(1, "program", 0, 1, 0) RECORD(2, "read", 0, 1, 0);
    static const uint32_t phase_before = 0U;
    const uint8_t zero = 0U;
    uint8_t byte = 0U;
    char text[512];
    struct choice_driver *driver = NULL;
    struct fsim_device *device = create_device();
    struct scan_cli_trace *trace = begin_trace(&fake_target);
    void *adapter = create_adapter(trace, device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, &zero, 1U));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(&phase_before, 1U, &driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(device, 2U, driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 1U, &zero, 1U));
    choice_driver_destroy(driver);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, &byte, 1U));
    trace_text(trace, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING(expected, text);
    destroy_adapter(trace, adapter);
    end_trace(trace);
    fsim_device_destroy(device);
}

/* A device that has run no operation starts a trace; a device that has run
 * operations and is given to create again, as a restarted library does, keeps its trace. The first
 * device runs one program, the second device is created and runs one read, which is then the whole
 * trace. */
static void
test_a_device_without_operations_starts_a_trace_and_a_device_with_operations_keeps_it(void)
{
    static const char expected_after_second_device[] = RECORD(1, "read", 0, 1, 0);
    static const char expected_after_recreate[] =
        RECORD(1, "read", 0, 1, 0) RECORD(2, "program", 2, 1, 0);
    const uint8_t zero = 0U;
    uint8_t byte = 0U;
    char text[512];
    struct fsim_device *first = create_device();
    struct fsim_device *second = create_device();
    struct scan_cli_trace *trace = begin_trace(&fake_target);
    void *first_adapter = create_adapter(trace, first);
    void *second_adapter = NULL;
    void *recreated_adapter = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(first, 0U, &zero, 1U));
    second_adapter = create_adapter(trace, second);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(second, 0U, &byte, 1U));
    trace_text(trace, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING(expected_after_second_device, text);
    recreated_adapter = create_adapter(trace, second);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(second, 2U, &zero, 1U));
    trace_text(trace, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING(expected_after_recreate, text);
    destroy_adapter(trace, recreated_adapter);
    destroy_adapter(trace, second_adapter);
    destroy_adapter(trace, first_adapter);
    end_trace(trace);
    fsim_device_destroy(second);
    fsim_device_destroy(first);
}

/* The recorder is bound until it ends: a second begin is refused, the refusal leaves the first
 * recorder in place, and a begin after the end succeeds. */
static void test_a_second_recorder_is_refused_while_one_is_bound(void)
{
    struct scan_cli_trace *first = begin_trace(&fake_target);
    struct scan_cli_trace *second = first;
    struct scan_cli_trace *third = NULL;

    TEST_ASSERT_EQUAL_INT(SCAN_CLI_TRACE_STATUS_BUSY, scan_cli_trace_begin(&fake_target, &second));
    TEST_ASSERT_NULL(second);
    end_trace(first);
    TEST_ASSERT_EQUAL_INT(SCAN_CLI_TRACE_STATUS_OK, scan_cli_trace_begin(&fake_target, &third));
    TEST_ASSERT_NOT_NULL(third);
    end_trace(third);
}

static void test_recorder_calls_refuse_null_arguments(void)
{
    struct scan_cli_trace *trace = begin_trace(&fake_target);
    struct scan_cli_trace *unchanged = trace;
    FILE *stream = tmpfile();

    if (stream == NULL) {
        TEST_FAIL_MESSAGE("the test stream cannot be created");
    }
    TEST_ASSERT_EQUAL_INT(SCAN_CLI_TRACE_STATUS_INVALID_ARGUMENT,
                          scan_cli_trace_begin(NULL, &unchanged));
    TEST_ASSERT_NULL(unchanged);
    TEST_ASSERT_EQUAL_INT(SCAN_CLI_TRACE_STATUS_INVALID_ARGUMENT,
                          scan_cli_trace_begin(&fake_target, NULL));
    TEST_ASSERT_NULL(scan_cli_trace_target(NULL));
    TEST_ASSERT_EQUAL_INT(SCAN_CLI_TRACE_STATUS_INVALID_ARGUMENT,
                          scan_cli_trace_write(NULL, stream));
    TEST_ASSERT_EQUAL_INT(SCAN_CLI_TRACE_STATUS_INVALID_ARGUMENT,
                          scan_cli_trace_write(trace, NULL));
    scan_cli_trace_end(NULL);
    end_trace(trace);
    if (fclose(stream) != 0) {
        TEST_FAIL_MESSAGE("the test stream cannot be closed");
    }
}

/* A stream that rejects the bytes makes the write fail with the I/O status. */
static void test_write_to_a_read_only_stream_reports_an_io_error(void)
{
    const uint8_t zero = 0U;
    struct fsim_device *device = create_device();
    struct scan_cli_trace *trace = begin_trace(&fake_target);
    void *adapter = create_adapter(trace, device);
    FILE *read_only = fopen("/dev/null", "rb");

    if (read_only == NULL) {
        TEST_FAIL_MESSAGE("the read-only stream cannot be opened");
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, &zero, 1U));
    TEST_ASSERT_EQUAL_INT(SCAN_CLI_TRACE_STATUS_IO_ERROR, scan_cli_trace_write(trace, read_only));
    if (fclose(read_only) != 0) {
        TEST_FAIL_MESSAGE("the read-only stream cannot be closed");
    }
    destroy_adapter(trace, adapter);
    end_trace(trace);
    fsim_device_destroy(device);
}

/* A replay through the traced LittleFS target. The geometry is 8 sectors of 256 bytes with 16-byte
 * units, where the update erases a sector, and the cut is operation 105, that erase (the torn
 * erase of docs/scan-campaign.md). */
static const struct scan_config littlefs_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};
#define CUT_AT_THE_ERASE        105U
#define TORN_ERASE_CHOICE_COUNT 2400U

/* Replays the case through the traced target when `traced` is true, and through the LittleFS target
 * itself otherwise. Returns the trace text in a buffer that the caller frees; it is empty when the
 * case is not traced. */
static char *replay_littlefs_case(bool traced, enum scan_fault_model model, const uint32_t *choices,
                                  size_t choice_count, struct scan_replay_result *result_out)
{
    char *text = calloc(1U << 20U, 1U);
    struct scan_cli_trace *trace = NULL;
    const struct scan_target *target = littlefs_scan_target();

    if (text == NULL) {
        TEST_FAIL_MESSAGE("the trace buffer cannot be allocated");
    }
    if (traced) {
        trace = begin_trace(littlefs_scan_target());
        target = scan_cli_trace_target(trace);
    }
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(target, &littlefs_config, model, CUT_AT_THE_ERASE,
                                           choices, choice_count, result_out));
    if (traced) {
        trace_text(trace, text, 1U << 20U);
        end_trace(trace);
    }
    return text;
}

/* One record of a trace, read back field by field. */
struct read_record {
    unsigned long long index;
    char operation[16];
    unsigned long long address;
    unsigned long long length;
    int result;
};

/* Returns the position just after `key` in the line that starts at `line`. */
static const char *after_key(const char *line, const char *key)
{
    const char *found = strstr(line, key);
    if (found == NULL) {
        TEST_FAIL_MESSAGE("a line of the trace lacks a field");
    }
    return found + strlen(key);
}

/* Reads the unsigned number that follows `key` in the line. */
static unsigned long long read_unsigned(const char *line, const char *key)
{
    char *end = NULL;
    const char *start = after_key(line, key);
    const unsigned long long value = strtoull(start, &end, 10);
    if (end == start) {
        TEST_FAIL_MESSAGE("a field of the trace is not a number");
    }
    return value;
}

static struct read_record read_line(const char *line)
{
    struct read_record record = {0U, {0}, 0U, 0U, 0};
    const char *operation = after_key(line, "\"operation\":\"");
    const char *result = after_key(line, "\"result\":");
    char *end = NULL;
    size_t length = 0U;

    record.index = read_unsigned(line, "\"operation_index\":");
    while (length < sizeof(record.operation) - 1U && operation[length] != '"') {
        record.operation[length] = operation[length];
        ++length;
    }
    record.address = read_unsigned(line, "\"address_bytes\":");
    record.length = read_unsigned(line, "\"length_bytes\":");
    record.result = (int)strtol(result, &end, 10);
    if (end == result) {
        TEST_FAIL_MESSAGE("the result of the trace is not a number");
    }
    return record;
}

/* Returns the start of line number `number`, counted from 1, of `text`. */
static const char *line_number(const char *text, unsigned long long number)
{
    const char *line = text;
    for (unsigned long long skipped = 1U; skipped < number; ++skipped) {
        line = strchr(line, '\n');
        if (line == NULL) {
            TEST_FAIL_MESSAGE("the trace has fewer lines than expected");
        }
        ++line;
    }
    return line;
}

/* Fails unless the operation indices of the trace are 1, 2, 3, ... with no gap and no restart. */
static void assert_lines_are_consecutive(const char *text)
{
    unsigned long long number = 0U;
    for (const char *line = text; *line != '\0'; line = strchr(line, '\n') + 1) {
        ++number;
        if (read_line(line).index != number) {
            char message[64];
            (void)snprintf(message, sizeof(message), "line %llu has another operation index",
                           number);
            TEST_FAIL_MESSAGE(message);
        }
    }
}

static void assert_the_cut_operation_is_the_erase_of_one_sector(const char *text)
{
    const struct read_record cut = read_line(line_number(text, CUT_AT_THE_ERASE));
    TEST_ASSERT_EQUAL_UINT64(CUT_AT_THE_ERASE, cut.index);
    TEST_ASSERT_EQUAL_STRING("erase", cut.operation);
    TEST_ASSERT_EQUAL_UINT64(0U, cut.address % 256U);
    TEST_ASSERT_EQUAL_UINT64(256U, cut.length);
    TEST_ASSERT_EQUAL_INT(-10, cut.result);
}

/* The torn erase and the clean cut after the same operation share the operations before it, so the
 * first 105 lines of their traces are the same bytes. The torn erase case measures the update on a
 * device of its own before it runs the case, so a trace that kept that device's operations too
 * would not number its lines 1, 2, 3, ... and would not match the clean cut's. Both end the cut
 * operation with the power-cut result, and the trace begins at operation 1. */
static void test_trace_of_a_replayed_case_holds_the_operations_of_the_case_device_only(void)
{
    static const uint32_t after_phase[1] = {1U};
    static const uint32_t torn_erase_choices[TORN_ERASE_CHOICE_COUNT] = {0U};
    struct scan_replay_result torn_result = {0};
    struct scan_replay_result cut_after_result = {0};
    char *torn = replay_littlefs_case(true, SCAN_FAULT_TORN_ERASE, torn_erase_choices,
                                      TORN_ERASE_CHOICE_COUNT, &torn_result);
    char *cut_after =
        replay_littlefs_case(true, SCAN_FAULT_CLEAN_CUT, after_phase, 1U, &cut_after_result);
    const char *torn_prefix_end = line_number(torn, CUT_AT_THE_ERASE + 1U);
    const char *cut_after_prefix_end = line_number(cut_after, CUT_AT_THE_ERASE + 1U);

    TEST_ASSERT_TRUE(torn_result.cut_triggered);
    TEST_ASSERT_TRUE(cut_after_result.cut_triggered);
    assert_lines_are_consecutive(torn);
    assert_lines_are_consecutive(cut_after);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)(torn_prefix_end - torn),
                             (uint64_t)(cut_after_prefix_end - cut_after));
    TEST_ASSERT_EQUAL_MEMORY(torn, cut_after, (size_t)(torn_prefix_end - torn));
    assert_the_cut_operation_is_the_erase_of_one_sector(torn);
    assert_the_cut_operation_is_the_erase_of_one_sector(cut_after);
    free(cut_after);
    free(torn);
}

/* A clean cut before the erase leaves the erase unrecorded, so the operation after the cut is
 * operation 105 with the result 0, and the first 104 lines are the same as the torn erase's. */
static void test_trace_of_a_cut_before_an_operation_resumes_at_the_cut_index(void)
{
    static const uint32_t before_phase[1] = {0U};
    static const uint32_t after_phase[1] = {1U};
    struct scan_replay_result before_result = {0};
    struct scan_replay_result after_result = {0};
    char *before =
        replay_littlefs_case(true, SCAN_FAULT_CLEAN_CUT, before_phase, 1U, &before_result);
    char *after = replay_littlefs_case(true, SCAN_FAULT_CLEAN_CUT, after_phase, 1U, &after_result);
    const char *before_prefix_end = line_number(before, CUT_AT_THE_ERASE);
    const char *after_prefix_end = line_number(after, CUT_AT_THE_ERASE);
    const struct read_record resumed = read_line(before_prefix_end);

    TEST_ASSERT_TRUE(before_result.cut_triggered);
    assert_lines_are_consecutive(before);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)(before_prefix_end - before),
                             (uint64_t)(after_prefix_end - after));
    TEST_ASSERT_EQUAL_MEMORY(before, after, (size_t)(before_prefix_end - before));
    TEST_ASSERT_EQUAL_UINT64(CUT_AT_THE_ERASE, resumed.index);
    TEST_ASSERT_EQUAL_INT(0, resumed.result);
    free(after);
    free(before);
}

/* The traced target changes nothing about the case: the outcome of each of the three replays is the
 * same as the outcome through the LittleFS target itself. */
static void test_traced_replays_report_the_same_outcome_as_untraced_replays(void)
{
    static const uint32_t after_phase[1] = {1U};
    static const uint32_t before_phase[1] = {0U};
    static const uint32_t torn_erase_choices[TORN_ERASE_CHOICE_COUNT] = {0U};
    const enum scan_fault_model models[3] = {SCAN_FAULT_TORN_ERASE, SCAN_FAULT_CLEAN_CUT,
                                             SCAN_FAULT_CLEAN_CUT};
    const uint32_t *const choices[3] = {torn_erase_choices, after_phase, before_phase};
    const size_t counts[3] = {TORN_ERASE_CHOICE_COUNT, 1U, 1U};

    for (size_t index = 0U; index < 3U; ++index) {
        struct scan_replay_result traced_result = {0};
        struct scan_replay_result plain_result = {0};
        char *traced_text = replay_littlefs_case(true, models[index], choices[index], counts[index],
                                                 &traced_result);
        char *plain_text = replay_littlefs_case(false, models[index], choices[index], counts[index],
                                                &plain_result);
        TEST_ASSERT_EQUAL_INT_MESSAGE(plain_result.cut_triggered, traced_result.cut_triggered,
                                      "cut_triggered");
        TEST_ASSERT_EQUAL_STRING(plain_result.details, traced_result.details);
        TEST_ASSERT_EQUAL_INT(plain_result.choices_exhausted, traced_result.choices_exhausted);
        TEST_ASSERT_EQUAL_STRING(plain_result.violation_rule, traced_result.violation_rule);
        free(plain_text);
        free(traced_text);
    }
}

/* Counts the flash operations that reach the observer that the harness attaches. */
static uint32_t harness_operation_count;

static void count_harness_operation(void *context, uint64_t operation_index,
                                    enum fsim_trace_operation operation, uint64_t address_bytes,
                                    uint64_t length_bytes)
{
    (void)context;
    (void)operation_index;
    (void)operation;
    (void)address_bytes;
    (void)length_bytes;
    ++harness_operation_count;
}

/* A device that has run operations keeps the observer of the harness when its adapter is created
 * again: the harness observes the operations that follow the restart, as a workload measure does.
 */
static void test_restart_keeps_the_observer_that_the_harness_set(void)
{
    const uint8_t zero = 0U;
    struct fsim_device *device = create_device();
    struct scan_cli_trace *trace = begin_trace(&fake_target);
    void *first_adapter = create_adapter(trace, device);
    void *restarted_adapter = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, &zero, 1U));
    harness_operation_count = 0U;
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_set_operation_observer(device, count_harness_operation, NULL));
    destroy_adapter(trace, first_adapter);
    restarted_adapter = create_adapter(trace, device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 1U, &zero, 1U));
    TEST_ASSERT_EQUAL_UINT32(1U, harness_operation_count);
    destroy_adapter(trace, restarted_adapter);
    end_trace(trace);
    fsim_device_destroy(device);
}

/* The cut at flash operation 2999 of SPIFFS seed 1294630033 is the first operation of the cold
 * restart that follows workload operation 50. A traced sample reports the outcome of the untraced
 * sample with the same choices: the same cut, step, details and choices. The replay reads two of
 * the three values. The cut operation is a read, and only a program or an erase draws a fault
 * model, so the second value is the cut phase, 0 for a cut before the operation; the third is never
 * read. */
static void test_traced_sample_of_a_cut_past_the_first_restart_reports_the_untraced_outcome(void)
{
    static const uint32_t choices[3] = {2998U, 0U, 0U};
    const struct fsim_geometry sixteen_sectors = {.sector_size_bytes = 4096U,
                                                  .sector_count = 16U,
                                                  .read_unit_bytes = 1U,
                                                  .program_unit_bytes = 1U};
    const struct scan_workload_config config = {.flash_geometry = sixteen_sectors,
                                                .workload_seed = 1294630033U,
                                                .key_count = 24U,
                                                .operation_count = 2000U,
                                                .restart_interval = 50U,
                                                .sample_count = 1U};
    struct choice_driver *plain_driver = NULL;
    struct choice_driver *traced_driver = NULL;
    struct scan_workload_outcome plain = {0};
    struct scan_workload_outcome traced = {0};
    struct scan_cli_trace *trace = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(choices, 3U, &plain_driver));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_workload_sample(spiffs_scan_target(), &config,
                                                                   plain_driver, &plain));
    TEST_ASSERT_EQUAL_UINT64(2999U, plain.cut_operation_index);
    TEST_ASSERT_EQUAL_INT(SCAN_FAULT_CLEAN_CUT, plain.fault_model);
    TEST_ASSERT_EQUAL_UINT64(50U, plain.interrupted_operation);
    TEST_ASSERT_EQUAL_INT(SCAN_WORKLOAD_STEP_RESTART, plain.interrupted_step);
    TEST_ASSERT_NULL(plain.rule);
    TEST_ASSERT_EQUAL_STRING("recovered state matches the state before the interrupted step",
                             plain.details);
    TEST_ASSERT_EQUAL_UINT64(2U, plain.choice_count);

    trace = begin_trace(spiffs_scan_target());
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(choices, 3U, &traced_driver));
    TEST_ASSERT_EQUAL_INT(
        SCAN_STATUS_OK,
        scan_run_workload_sample(scan_cli_trace_target(trace), &config, traced_driver, &traced));
    TEST_ASSERT_EQUAL_UINT64(plain.cut_operation_index, traced.cut_operation_index);
    TEST_ASSERT_EQUAL_INT(plain.fault_model, traced.fault_model);
    TEST_ASSERT_EQUAL_UINT64(plain.interrupted_operation, traced.interrupted_operation);
    TEST_ASSERT_EQUAL_INT(plain.interrupted_step, traced.interrupted_step);
    TEST_ASSERT_NULL(traced.rule);
    TEST_ASSERT_EQUAL_STRING(plain.details, traced.details);
    TEST_ASSERT_EQUAL_UINT64(plain.choice_count, traced.choice_count);

    scan_workload_outcome_destroy(&traced);
    scan_workload_outcome_destroy(&plain);
    choice_driver_destroy(traced_driver);
    choice_driver_destroy(plain_driver);
    end_trace(trace);
}

/* Room for the text of the longest trace of the tests below, which holds 6,773 records. */
#define TRACE_TEXT_BYTES ((size_t)2U * 1024U * 1024U)

static char trace_text_buffer[TRACE_TEXT_BYTES];

/* Counts the records of a trace text, one record per line. */
static size_t count_records(const char *text)
{
    size_t records = 0U;
    for (const char *line = text; (line = strchr(line, '\n')) != NULL; ++line) {
        ++records;
    }
    return records;
}

/* A traced sample of a cut five operations into the first restart records the operations before
 * the cut and the recovery that follows it. Operations 3098 to 3103 are the restart's reads, which
 * run before the cut. The cut lands before operation 3104, so the trace resumes there with the
 * recovery's first read. The trace holds 6,773 records, and its last record is the program of
 * operation 6773. */
static void test_traced_sample_past_the_first_restart_records_the_operations_around_the_cut(void)
{
    static const uint32_t choices[3] = {3004U, 0U, 0U};
    const struct fsim_geometry sixteen_sectors = {.sector_size_bytes = 4096U,
                                                  .sector_count = 16U,
                                                  .read_unit_bytes = 1U,
                                                  .program_unit_bytes = 1U};
    const struct scan_workload_config config = {.flash_geometry = sixteen_sectors,
                                                .workload_seed = 1294630033U,
                                                .key_count = 24U,
                                                .operation_count = 2000U,
                                                .restart_interval = 50U,
                                                .sample_count = 1U};
    const char last_record[] = RECORD(6773, "program", 7684, 1, 0);
    struct choice_driver *driver = NULL;
    struct scan_workload_outcome outcome = {0};
    struct scan_cli_trace *trace = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(choices, 3U, &driver));
    trace = begin_trace(spiffs_scan_target());
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_run_workload_sample(scan_cli_trace_target(trace),
                                                                   &config, driver, &outcome));
    TEST_ASSERT_EQUAL_UINT64(3005U, outcome.cut_operation_index);
    TEST_ASSERT_EQUAL_INT(SCAN_WORKLOAD_STEP_RESTART, outcome.interrupted_step);
    trace_text(trace, trace_text_buffer, sizeof(trace_text_buffer));
    const char *const text = trace_text_buffer;
    TEST_ASSERT_EQUAL_UINT64(6773U, count_records(text));
    TEST_ASSERT_NOT_NULL(
        strstr(text, RECORD(3098, "read", 252, 2, 0) RECORD(3099, "read", 254, 2, 0)));
    TEST_ASSERT_NOT_NULL(
        strstr(text, RECORD(3103, "read", 8446, 2, 0) RECORD(3104, "read", 252, 2, 0)));
    TEST_ASSERT_EQUAL_STRING(last_record, text + strlen(text) - strlen(last_record));

    scan_workload_outcome_destroy(&outcome);
    choice_driver_destroy(driver);
    end_trace(trace);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_traced_target_forwards_each_call_to_the_target_it_wraps);
    RUN_TEST(test_traced_target_passes_the_inner_adapter_to_the_wrapped_target);
    RUN_TEST(test_trace_holds_the_operations_of_the_device_in_order);
    RUN_TEST(test_trace_leaves_out_the_operations_that_the_device_refuses);
    RUN_TEST(test_trace_of_a_device_without_operations_is_empty);
    RUN_TEST(test_operations_that_a_power_cut_interrupted_are_recorded_with_the_power_cut_result);
    RUN_TEST(test_operations_that_a_worn_sector_failed_are_recorded_with_the_failed_result);
    RUN_TEST(test_a_clean_cut_before_an_operation_leaves_no_record);
    RUN_TEST(test_a_device_without_operations_starts_a_trace_and_a_device_with_operations_keeps_it);
    RUN_TEST(test_a_second_recorder_is_refused_while_one_is_bound);
    RUN_TEST(test_recorder_calls_refuse_null_arguments);
    RUN_TEST(test_write_to_a_read_only_stream_reports_an_io_error);
    RUN_TEST(test_trace_of_a_replayed_case_holds_the_operations_of_the_case_device_only);
    RUN_TEST(test_trace_of_a_cut_before_an_operation_resumes_at_the_cut_index);
    RUN_TEST(test_traced_replays_report_the_same_outcome_as_untraced_replays);
    RUN_TEST(test_restart_keeps_the_observer_that_the_harness_set);
    RUN_TEST(test_traced_sample_of_a_cut_past_the_first_restart_reports_the_untraced_outcome);
    RUN_TEST(test_traced_sample_past_the_first_restart_records_the_operations_around_the_cut);
    return UNITY_END();
}
