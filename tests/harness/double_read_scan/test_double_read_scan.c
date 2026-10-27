/* Statuses that no test returns: NO_MEMORY, from host allocations; DEVICE_ERROR, which the run
 * returns when the simulator or the library fails on a supported geometry, and the checker when the
 * run's device does not hold a byte of an operation that it completed; and COUNTER_OVERFLOW, which
 * the record builder returns for a record longer than its counters hold. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <double_read/double_read.h>
#include <double_read_scan/double_read_scan.h>
#include <littlefs_kv/scan_target.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <unity.h>

/* One checked run of littlefs on 8 sectors of 256 bytes, read and programmed 16 bytes at a time,
 * with the workload seed 0x20261018 (539365400) and a bound of one value change. The cut is the
 * update's first program, operation 33, 32 bytes at address 480; its seeded driver completes 1
 * unit, so the second unit holds deferred bits in bytes 496 to 508, the bytes whose programmed
 * value is not 0xFF. The choices are 2 and 22 zeros, and the run takes 20 of them: the first read
 * of the sector, operation 36 by instance 2's mount, draws the state 2 and the value 0 for byte 496
 * and the state 0 for bytes 497 to 508, 14 choices; each of the 6 later reads of byte 496 draws
 * its value, 0, as no value has changed; operation 56 erases the sector. The call stacks of the
 * events, resolved by tests/scripts/test_check_double_reads.py, show each read in
 * lfs_dir_fetchmatch:
 * - operations 39 and 41: lfs_kv_get of instance 2, for the state rule and the copy of the values;
 * - operation 44: the mount of instance 3, the second cold mount;
 * - operations 47, 49 and 51: lfs_kv_get and lfs_kv_put of instance 3, for the mount comparison,
 *   the absent probe key and the write probe. */

static const struct scan_config littlefs_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

#define CUT_OPERATION   33U
#define CHOICE_COUNT    23U
#define RECORD_CAPACITY 8U
#define LINE_CAPACITY   2048U

#define RECORD_START                                                                               \
    "{\"schema_version\":1,\"record_type\":\"double_read_event\",\"library\":\"littlefs\","        \
    "\"workload_seed\":539365400,\"cut_operation_index\":33,\"max_value_changes\":1,"              \
    "\"retry_interrupted_update\":false,\"preload_before_update\":false,"                          \
    "\"choose_completed_units\":false,\"choice_sequence\":[2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,"   \
    "0,0],"

#define RECORD_EVENT(event, operation, instance, previous_operation, previous_instance)            \
    RECORD_START "\"event\":\"" event "\",\"operation_index\":" operation                          \
                 ",\"instance\":" instance                                                         \
                 ",\"byte_address\":496,\"previous_operation_index\":" previous_operation          \
                 ",\"previous_instance\":" previous_instance ",\"call_stack\":["

void setUp(void)
{
}

void tearDown(void)
{
}

static void fill_choices(uint32_t *choices)
{
    memset(choices, 0, CHOICE_COUNT * sizeof(*choices));
    choices[0] = 2U;
}

static FILE *open_stream(void)
{
    FILE *stream = tmpfile();
    if (stream == NULL) {
        TEST_FAIL_MESSAGE("no temporary file for the records");
    }
    return stream;
}

/* Reads the lines of `stream` into `lines` and returns their number. */
static size_t read_lines(FILE *stream, char lines[][LINE_CAPACITY], size_t capacity)
{
    size_t count = 0U;

    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    while (count < capacity && fgets(lines[count], LINE_CAPACITY, stream) != NULL) {
        ++count;
    }
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    return count;
}

/* Checks that `line` starts with `start`, then holds a call stack of decimal offsets, and ends
 * with "]}" and LF. */
static void expect_record(const char *line, const char *start, size_t index)
{
    char message[32];
    const size_t start_length = strlen(start);
    const size_t length = strlen(line);

    (void)snprintf(message, sizeof(message), "record %u", (unsigned)index);
    TEST_ASSERT_EQUAL_STRING_LEN_MESSAGE(start, line, start_length, message);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(strspn(&line[start_length], "0123456789,"),
                                   length - start_length - 3U, message);
    TEST_ASSERT_EQUAL_STRING_MESSAGE("]}\n", &line[length - 3U], message);
}

static void test_run_writes_one_record_per_event_with_the_choices_it_took(void)
{
    static const char *const starts[6] = {
        RECORD_EVENT("read_again_by_one_instance", "39", "2", "36", "2"),
        RECORD_EVENT("read_again_by_one_instance", "41", "2", "39", "2"),
        RECORD_EVENT("read_again_by_a_later_instance", "44", "3", "41", "2"),
        RECORD_EVENT("read_again_by_one_instance", "47", "3", "44", "3"),
        RECORD_EVENT("read_again_by_one_instance", "49", "3", "47", "3"),
        RECORD_EVENT("read_again_by_one_instance", "51", "3", "49", "3")};
    static char lines[RECORD_CAPACITY][LINE_CAPACITY];
    uint32_t choices[CHOICE_COUNT];
    struct double_read_scan_counts counts;
    struct scan_deferred_result result;
    FILE *stream = open_stream();

    fill_choices(choices);
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_scan_run(littlefs_scan_target(), &littlefs_config,
                                               CUT_OPERATION, 1U, choices, CHOICE_COUNT, stream,
                                               &counts, &result));
    TEST_ASSERT_EQUAL_UINT(6U, read_lines(stream, lines, RECORD_CAPACITY));
    for (size_t index = 0U; index < 6U; ++index) {
        expect_record(lines[index], starts[index], index);
    }
    TEST_ASSERT_EQUAL_UINT64(5U, counts.events[DOUBLE_READ_READ_AGAIN_BY_ONE_INSTANCE]);
    TEST_ASSERT_EQUAL_UINT64(1U, counts.events[DOUBLE_READ_READ_AGAIN_BY_A_LATER_INSTANCE]);
    TEST_ASSERT_EQUAL_UINT64(0U, counts.events[DOUBLE_READ_PROGRAMMED_WHILE_UNSETTLED]);
    TEST_ASSERT_EQUAL_UINT64(0U, counts.events[DOUBLE_READ_PROGRAMMED_WITHOUT_A_READ]);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", result.details);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_EQUAL_UINT64(1U, result.completed_unit_count);
}

/* With the state 0 for each of the 13 deferred bytes, which the first read draws, no byte has
 * unstable bits: no record and no event. */
static void test_run_without_unstable_bits_writes_no_record(void)
{
    static char lines[RECORD_CAPACITY][LINE_CAPACITY];
    const uint32_t choices[16] = {0U};
    struct double_read_scan_counts counts;
    struct scan_deferred_result result;
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_scan_run(littlefs_scan_target(), &littlefs_config,
                                               CUT_OPERATION, 1U, choices, 16U, stream, &counts,
                                               &result));
    TEST_ASSERT_EQUAL_UINT(0U, read_lines(stream, lines, RECORD_CAPACITY));
    for (size_t kind = 0U; kind < DOUBLE_READ_EVENT_KIND_COUNT; ++kind) {
        TEST_ASSERT_EQUAL_UINT64(0U, counts.events[kind]);
    }
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

/* With the choice 2 alone, the first read of byte 496 has no value to draw: the run runs out of
 * choices before any event, and writes no record. */
static void test_run_that_runs_out_of_choices_reports_exhaustion(void)
{
    static char lines[RECORD_CAPACITY][LINE_CAPACITY];
    const uint32_t choices[1] = {2U};
    struct double_read_scan_counts counts;
    struct scan_deferred_result result;
    FILE *stream = open_stream();

    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_OK,
                          double_read_scan_run(littlefs_scan_target(), &littlefs_config,
                                               CUT_OPERATION, 1U, choices, 1U, stream, &counts,
                                               &result));
    TEST_ASSERT_EQUAL_UINT(0U, read_lines(stream, lines, RECORD_CAPACITY));
    TEST_ASSERT_EQUAL_UINT64(0U, counts.events[DOUBLE_READ_READ_AGAIN_BY_ONE_INSTANCE]);
    TEST_ASSERT_TRUE(result.choices_exhausted);
    TEST_ASSERT_NULL(result.violation_rule);
}

/* Fills the outputs, runs with the given arguments, expects `expected`, and checks that the
 * outputs are cleared. */
static void expect_refused(const struct scan_target *target, const struct scan_config *config,
                           uint64_t cut, const uint32_t *choices, size_t count, FILE *stream,
                           enum double_read_status expected)
{
    struct double_read_scan_counts counts;
    struct scan_deferred_result result;

    memset(&counts, 0xA5, sizeof(counts));
    memset(&result, 0xA5, sizeof(result));
    TEST_ASSERT_EQUAL_INT(expected, double_read_scan_run(target, config, cut, 1U, choices, count,
                                                         stream, &counts, &result));
    for (size_t kind = 0U; kind < DOUBLE_READ_EVENT_KIND_COUNT; ++kind) {
        TEST_ASSERT_EQUAL_UINT64(0U, counts.events[kind]);
    }
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_NULL(result.details);
    TEST_ASSERT_FALSE(result.choices_exhausted);
    TEST_ASSERT_EQUAL_UINT64(0U, result.completed_unit_count);
}

/* Operation 105 is the update's erase, not a program. */
static void test_run_refuses_bad_arguments_and_clears_the_outputs(void)
{
    uint32_t choices[CHOICE_COUNT];
    struct double_read_scan_counts counts;
    struct scan_deferred_result result;
    FILE *stream = open_stream();

    fill_choices(choices);
    expect_refused(NULL, &littlefs_config, CUT_OPERATION, choices, CHOICE_COUNT, stream,
                   DOUBLE_READ_STATUS_INVALID_ARGUMENT);
    expect_refused(littlefs_scan_target(), NULL, CUT_OPERATION, choices, CHOICE_COUNT, stream,
                   DOUBLE_READ_STATUS_INVALID_ARGUMENT);
    expect_refused(littlefs_scan_target(), &littlefs_config, CUT_OPERATION, choices, CHOICE_COUNT,
                   NULL, DOUBLE_READ_STATUS_INVALID_ARGUMENT);
    expect_refused(littlefs_scan_target(), &littlefs_config, CUT_OPERATION, NULL, CHOICE_COUNT,
                   stream, DOUBLE_READ_STATUS_INVALID_ARGUMENT);
    expect_refused(littlefs_scan_target(), &littlefs_config, 105U, choices, CHOICE_COUNT, stream,
                   DOUBLE_READ_STATUS_INVALID_ARGUMENT);
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_scan_run(littlefs_scan_target(), &littlefs_config,
                                               CUT_OPERATION, 1U, choices, CHOICE_COUNT, stream,
                                               NULL, &result));
    TEST_ASSERT_EQUAL_INT(DOUBLE_READ_STATUS_INVALID_ARGUMENT,
                          double_read_scan_run(littlefs_scan_target(), &littlefs_config,
                                               CUT_OPERATION, 1U, choices, CHOICE_COUNT, stream,
                                               &counts, NULL));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* The run of six events, with a stream that cannot be written. */
static void test_run_with_a_stream_that_cannot_be_written_reports_io_error(void)
{
    uint32_t choices[CHOICE_COUNT];
    FILE *stream = fopen("/dev/null", "r");

    TEST_ASSERT_NOT_NULL(stream);
    fill_choices(choices);
    expect_refused(littlefs_scan_target(), &littlefs_config, CUT_OPERATION, choices, CHOICE_COUNT,
                   stream, DOUBLE_READ_STATUS_IO_ERROR);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_run_writes_one_record_per_event_with_the_choices_it_took);
    RUN_TEST(test_run_without_unstable_bits_writes_no_record);
    RUN_TEST(test_run_that_runs_out_of_choices_reports_exhaustion);
    RUN_TEST(test_run_refuses_bad_arguments_and_clears_the_outputs);
    RUN_TEST(test_run_with_a_stream_that_cannot_be_written_reports_io_error);
    return UNITY_END();
}
