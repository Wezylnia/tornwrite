#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <flashsim/trace_replay.h>
#include <unity.h>

#include "inexact_assertions.h"
#include "input_generator.h"

/* Statuses that no test returns: NO_MEMORY of fsim_trace_replay and of
 * fsim_trace_write_replay_result and COUNTER_OVERFLOW of the latter. They come from an allocation
 * that fails or a record text that overflows its size, and no test has a hook to cause either. */

/* A device of four sectors of 16 bytes, with byte-sized read and program units. */
static const struct fsim_geometry byte_geometry = {
    .sector_size_bytes = 16U, .sector_count = 4U, .read_unit_bytes = 1U, .program_unit_bytes = 1U};
#define BYTE_DEVICE_BYTES 64U

/* A device of four sectors of 16 bytes, with read and program units of four bytes. */
static const struct fsim_geometry unit_geometry = {
    .sector_size_bytes = 16U, .sector_count = 4U, .read_unit_bytes = 4U, .program_unit_bytes = 4U};

static const struct fsim_timing literal_timing = {
    .read_ns_per_byte = 2U, .program_ns_per_byte = 3U, .erase_ns_per_sector = 100U};

/* One flash_operation record as the writer encodes it. */
#define RECORD(index, operation, address, length, result)                                          \
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":" #index        \
    ",\"operation\":\"" operation "\",\"address_bytes\":" #address ",\"length_bytes\":" #length    \
    ",\"result\":" #result "}\n"

void setUp(void)
{
}

void tearDown(void)
{
}

/* Creates a device with `timing` and fails the test when it cannot. */
static struct fsim_device *create_device(const struct fsim_geometry *geometry,
                                         const struct fsim_timing *timing)
{
    struct fsim_device *device = NULL;
    if (fsim_device_create(geometry, &fsim_profile_generic_nor, &device) != FSIM_STATUS_OK ||
        fsim_device_set_timing(device, timing) != FSIM_STATUS_OK) {
        TEST_FAIL_MESSAGE("the test device cannot be created");
    }
    return device;
}

/* Returns a stream that holds `length` bytes of `text`, positioned at its start. */
static FILE *stream_of(const char *text, size_t length)
{
    FILE *stream = tmpfile();
    if (stream == NULL || fwrite(text, 1U, length, stream) != length || fflush(stream) != 0 ||
        fseek(stream, 0L, SEEK_SET) != 0) {
        TEST_FAIL_MESSAGE("the test stream cannot be written");
    }
    return stream;
}

static void close_stream(FILE *stream)
{
    if (fclose(stream) != 0) {
        TEST_FAIL_MESSAGE("the test stream cannot be closed");
    }
}

/* Replays `text` onto `device` and returns the status of the replay. */
static enum fsim_status replay_text(struct fsim_device *device, const char *text,
                                    struct fsim_trace_replay_summary *summary)
{
    FILE *stream = stream_of(text, strlen(text));
    const enum fsim_status status = fsim_trace_replay(device, stream, summary);
    close_stream(stream);
    return status;
}

/* Returns the whole text that `stream` holds, up to `capacity` - 1 bytes. */
static void read_stream_text(FILE *stream, char *text, size_t capacity)
{
    if (fflush(stream) != 0 || fseek(stream, 0L, SEEK_SET) != 0) {
        TEST_FAIL_MESSAGE("the test stream cannot be rewound");
    }
    const size_t length = fread(text, 1U, capacity - 1U, stream);
    text[length] = '\0';
}

/* Reads the first `length` bytes of `device` into `bytes`. The read is one more operation of the
 * device, so callers read the statistics first. */
static void read_device(struct fsim_device *device, uint8_t *bytes, size_t length)
{
    if (fsim_read(device, 0U, bytes, length) != FSIM_STATUS_OK) {
        TEST_FAIL_MESSAGE("the device cannot be read");
    }
}

static void assert_summary(const struct fsim_trace_replay_summary *summary, uint64_t records,
                           uint64_t operations, uint64_t reads, uint64_t programs, uint64_t erases,
                           uint64_t nonzero)
{
    TEST_ASSERT_EQUAL_UINT64(records, summary->record_count);
    TEST_ASSERT_EQUAL_UINT64(operations, summary->operation_count);
    TEST_ASSERT_EQUAL_UINT64(reads, summary->read_count);
    TEST_ASSERT_EQUAL_UINT64(programs, summary->program_count);
    TEST_ASSERT_EQUAL_UINT64(erases, summary->erase_count);
    TEST_ASSERT_EQUAL_UINT64(nonzero, summary->nonzero_result_count);
}

static void assert_erase_counts(const struct fsim_device *device, const uint64_t *expected,
                                size_t sector_count)
{
    for (size_t sector = 0U; sector < sector_count; ++sector) {
        uint64_t actual = UINT64_MAX;
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(device, sector, &actual));
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(expected[sector], actual, "erase count of a sector");
    }
}

/* Seven operations of the four-sector device, hand-written. */
#define SEVEN_OPERATION_TRACE                                                                      \
    RECORD(1, "program", 0, 4, 0)                                                                  \
    RECORD(2, "read", 4, 8, 0)                                                                     \
    RECORD(3, "erase", 16, 16, 0)                                                                  \
    RECORD(4, "program", 16, 16, 0)                                                                \
    RECORD(5, "erase", 16, 16, 0)                                                                  \
    RECORD(6, "erase", 48, 16, 0)                                                                  \
    RECORD(7, "read", 0, 1, 0)

/* The time of the seven operations, at 2 ns per read byte, 3 ns per program byte and 100 ns per
 * erase: 12 (program of 4 bytes) + 16 (read of 8) + 100 (erase) + 48 (program of 16) + 100
 * (erase) + 100 (erase) + 2 (read of 1) = 378 ns. Sector 1 is erased at operations 3 and 5 and
 * sector 3 at operation 6, so the erase counts are 0, 2, 0 and 1. The image ends with the four
 * zero bytes that operation 1 programmed in sector 0, which no erase reaches; the program of
 * operation 4 is erased by operation 5. */
static void test_replay_applies_each_operation_and_reports_literal_counts_time_and_wear(void)
{
    static const uint64_t expected_wear[4] = {0U, 2U, 0U, 1U};
    uint8_t expected_image[BYTE_DEVICE_BYTES];
    uint8_t image[BYTE_DEVICE_BYTES];
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);

    memset(expected_image, 0xFF, sizeof(expected_image));
    memset(expected_image, 0x00, 4U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, replay_text(device, SEVEN_OPERATION_TRACE, &summary));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    assert_summary(&summary, 7U, 7U, 2U, 2U, 3U, 0U);
    TEST_ASSERT_EQUAL_UINT64(7U, stats.operation_count);
    TEST_ASSERT_EQUAL_UINT64(378U, stats.simulated_time_ns);
    assert_erase_counts(device, expected_wear, 4U);
    read_device(device, image, sizeof(image));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_image, image, sizeof(image));
    fsim_device_destroy(device);
}

/* The program of operation 2 and the erase of operation 3 return the power-cut status, -10, so
 * they are counted and not applied: bytes 4 to 7 stay erased, sector 0 is not erased, and neither
 * takes time or wear. The program of 4 bytes (12 ns) and the read of 2 bytes (4 ns) take 16 ns. */
static void test_replay_counts_records_with_a_nonzero_result_and_does_not_apply_them(void)
{
    static const char trace[] = RECORD(1, "program", 0, 4, 0) RECORD(2, "program", 4, 4, -10)
        RECORD(3, "erase", 0, 16, -10) RECORD(4, "read", 0, 2, 0);
    static const uint64_t expected_wear[4] = {0U, 0U, 0U, 0U};
    uint8_t expected_image[BYTE_DEVICE_BYTES];
    uint8_t image[BYTE_DEVICE_BYTES];
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);

    memset(expected_image, 0xFF, sizeof(expected_image));
    memset(expected_image, 0x00, 4U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, replay_text(device, trace, &summary));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    assert_summary(&summary, 4U, 2U, 1U, 1U, 0U, 2U);
    TEST_ASSERT_EQUAL_UINT64(2U, stats.operation_count);
    TEST_ASSERT_EQUAL_UINT64(16U, stats.simulated_time_ns);
    assert_erase_counts(device, expected_wear, 4U);
    read_device(device, image, sizeof(image));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_image, image, sizeof(image));
    fsim_device_destroy(device);
}

/* A read leaves the erased bytes it read in the replay's read buffer, which a later program must
 * not write: the program of bytes 8 to 15 after the read of bytes 0 to 7 clears them to 0x00. The
 * two operations take 8 * 2 + 8 * 3 = 40 ns. */
static void test_replay_programs_zero_bytes_whatever_a_read_returned_before(void)
{
    static const char trace[] = RECORD(1, "read", 0, 8, 0) RECORD(2, "program", 8, 8, 0);
    uint8_t expected_image[BYTE_DEVICE_BYTES];
    uint8_t image[BYTE_DEVICE_BYTES];
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);

    memset(expected_image, 0xFF, sizeof(expected_image));
    memset(&expected_image[8], 0x00, 8U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, replay_text(device, trace, &summary));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    assert_summary(&summary, 2U, 2U, 1U, 1U, 0U, 0U);
    TEST_ASSERT_EQUAL_UINT64(40U, stats.simulated_time_ns);
    read_device(device, image, sizeof(image));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_image, image, sizeof(image));
    fsim_device_destroy(device);
}

static void test_replay_of_an_empty_stream_applies_nothing(void)
{
    struct fsim_trace_replay_summary summary = {7U, 7U, 7U, 7U, 7U, 7U};
    struct fsim_stats stats = {7U, 7U};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, replay_text(device, "", &summary));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    assert_summary(&summary, 0U, 0U, 0U, 0U, 0U, 0U);
    TEST_ASSERT_EQUAL_UINT64(0U, stats.operation_count);
    TEST_ASSERT_EQUAL_UINT64(0U, stats.simulated_time_ns);
    fsim_device_destroy(device);
}

/* The last byte, the whole device and the last sector are in range. */
static void test_replay_accepts_the_last_byte_the_whole_device_and_the_last_sector(void)
{
    static const char trace[] =
        RECORD(1, "program", 63, 1, 0) RECORD(2, "read", 0, 64, 0) RECORD(3, "erase", 48, 16, 0);
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, replay_text(device, trace, &summary));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    assert_summary(&summary, 3U, 3U, 1U, 1U, 1U, 0U);
    /* 1 program byte at 3 ns, 64 read bytes at 2 ns and one erase at 100 ns. */
    TEST_ASSERT_EQUAL_UINT64(231U, stats.simulated_time_ns);
    fsim_device_destroy(device);
}

/* Replays `second` after one valid program record, and checks that the replay stops at it with
 * `expected_status`, having applied the first record only. */
static void assert_second_record_fails_with(const char *second, enum fsim_status expected_status)
{
    char trace[1024];
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);

    (void)snprintf(trace, sizeof(trace), RECORD(1, "program", 0, 4, 0) "%s\n", second);
    TEST_ASSERT_EQUAL_INT_MESSAGE(expected_status, replay_text(device, trace, &summary), second);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    assert_summary(&summary, 2U, 1U, 0U, 1U, 0U, 0U);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(1U, stats.operation_count, second);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(12U, stats.simulated_time_ns, second);
    fsim_device_destroy(device);
}

/* One byte past the end of the device, in each of the three ways a range can leave it. */
static void test_replay_refuses_a_range_one_past_the_device_with_out_of_range(void)
{
    assert_second_record_fails_with(RECORD(2, "program", 63, 2, 0), FSIM_STATUS_OUT_OF_RANGE);
    assert_second_record_fails_with(RECORD(2, "read", 0, 65, 0), FSIM_STATUS_OUT_OF_RANGE);
    assert_second_record_fails_with(RECORD(2, "read", 64, 1, 0), FSIM_STATUS_OUT_OF_RANGE);
    assert_second_record_fails_with(RECORD(2, "erase", 64, 16, 0), FSIM_STATUS_OUT_OF_RANGE);
}

/* An address or a length at the largest 64-bit value overflows an end address that is formed by
 * addition. */
static void test_replay_refuses_the_largest_address_and_length_without_overflow(void)
{
    assert_second_record_fails_with(RECORD(2, "program", 18446744073709551615, 1, 0),
                                    FSIM_STATUS_OUT_OF_RANGE);
    assert_second_record_fails_with(RECORD(2, "read", 1, 18446744073709551615, 0),
                                    FSIM_STATUS_OUT_OF_RANGE);
    assert_second_record_fails_with(RECORD(2, "erase", 18446744073709551600, 16, 0),
                                    FSIM_STATUS_OUT_OF_RANGE);
}

/* An erase is one whole sector: the address is the start of a sector and the length its size. */
static void test_replay_refuses_an_erase_that_is_not_one_whole_sector(void)
{
    assert_second_record_fails_with(RECORD(2, "erase", 8, 16, 0), FSIM_STATUS_INVALID_TRACE);
    assert_second_record_fails_with(RECORD(2, "erase", 16, 8, 0), FSIM_STATUS_INVALID_TRACE);
    assert_second_record_fails_with(RECORD(2, "erase", 0, 15, 0), FSIM_STATUS_INVALID_TRACE);
    assert_second_record_fails_with(RECORD(2, "erase", 0, 17, 0), FSIM_STATUS_INVALID_TRACE);
    assert_second_record_fails_with(RECORD(2, "erase", 0, 32, 0), FSIM_STATUS_INVALID_TRACE);
}

/* A length of zero is not a record, because the simulator does not count an empty operation, and
 * an operation index is one-based. */
static void test_replay_refuses_a_zero_length_and_a_zero_operation_index(void)
{
    assert_second_record_fails_with(RECORD(2, "read", 0, 0, 0), FSIM_STATUS_INVALID_TRACE);
    assert_second_record_fails_with(RECORD(2, "program", 0, 0, 0), FSIM_STATUS_INVALID_TRACE);
    assert_second_record_fails_with(RECORD(0, "read", 0, 1, 0), FSIM_STATUS_INVALID_TRACE);
}

/* The alignment of the device's units is the simulator's rule, so its status comes back as it is.
 */
static void test_replay_returns_the_alignment_status_of_a_misaligned_operation(void)
{
    static const char program_trace[] = RECORD(1, "program", 4, 4, 0) RECORD(2, "program", 0, 3, 0);
    static const char read_trace[] = RECORD(1, "program", 4, 4, 0) RECORD(2, "read", 1, 4, 0);
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_device *device = create_device(&unit_geometry, &literal_timing);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_ALIGNMENT, replay_text(device, program_trace, &summary));
    assert_summary(&summary, 2U, 1U, 0U, 1U, 0U, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_ALIGNMENT, replay_text(device, read_trace, &summary));
    assert_summary(&summary, 2U, 1U, 0U, 1U, 0U, 0U);
    fsim_device_destroy(device);
}

/* A device that a power cut interrupted refuses every operation until it is reopened. */
static void test_replay_returns_the_interrupted_status_of_a_cut_device(void)
{
    static const char trace[] = RECORD(1, "read", 0, 1, 0);
    const uint32_t phase_after = 1U;
    const uint8_t zero_byte = 0x00U;
    struct choice_driver *choices = NULL;
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(&phase_after, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(device, 1U, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 0U, &zero_byte, 1U));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_DEVICE_INTERRUPTED, replay_text(device, trace, &summary));
    assert_summary(&summary, 1U, 0U, 0U, 0U, 0U, 0U);
    fsim_device_destroy(device);
}

/* At the largest read rate, one byte takes UINT64_MAX ns, so the second read overflows the clock.
 */
static void test_replay_returns_the_counter_overflow_status_of_the_clock(void)
{
    static const char trace[] = RECORD(1, "read", 0, 1, 0) RECORD(2, "read", 0, 1, 0);
    const struct fsim_timing maximum_timing = {
        .read_ns_per_byte = UINT64_MAX, .program_ns_per_byte = 0U, .erase_ns_per_sector = 0U};
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = create_device(&byte_geometry, &maximum_timing);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_COUNTER_OVERFLOW, replay_text(device, trace, &summary));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    assert_summary(&summary, 2U, 1U, 1U, 0U, 0U, 0U);
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, stats.simulated_time_ns);
    fsim_device_destroy(device);
}

/* Records that each break the schema in one way. */
static const char *const malformed[] = {
    "",
    "not a record",
    "{}",
    "{\"schema_version\":2,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1,\"result\":0}",
    "{\"schema_version\":1,\"record_type\":\"scan_result\",\"operation_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1,\"result\":0}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation\":\"read\","
    "\"operation_index\":2,\"address_bytes\":0,\"length_bytes\":1,\"result\":0}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1,\"result\":0,\"extra\":1}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"write\",\"address_bytes\":0,\"length_bytes\":1,\"result\":0}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"rea\",\"address_bytes\":0,\"length_bytes\":1,\"result\":0}",
    "{\"schema_version\":1,\"record_type\":\"flash\",\"operation_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1,\"result\":0}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":-1,\"length_bytes\":1,\"result\":0}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1,\"result\":1}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1,\"result\":-2147483649}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\","
    "\"operation_index\":18446744073709551616,\"operation\":\"read\",\"address_bytes\":0,"
    "\"length_bytes\":1,\"result\":0}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1,\"result\":0}x",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1,\"result\":0",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":02,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1,\"result\":0}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1.5,\"result\":0}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"read,\"address_bytes\":0,\"length_bytes\":1,\"result\":0}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\" 2,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1,\"result\":0}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"op_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1,\"result\":0}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":,\"length_bytes\":1,\"result\":0}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1,\"result\":-}",
    "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":2,"
    "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1,\"result\":0;",
};

/* A record that breaks the schema in one way. Each line is the second record, after a valid one. */
static void test_replay_refuses_each_malformed_record_with_invalid_trace(void)
{
    for (size_t index = 0U; index < sizeof(malformed) / sizeof(malformed[0]); ++index) {
        assert_second_record_fails_with(malformed[index], FSIM_STATUS_INVALID_TRACE);
    }
}

/* A NUL byte ends a C string, so a reader that took its lines as C strings would read the record
 * before the NUL and accept it. The bytes after the NUL make the line a malformed one. */
static void test_replay_refuses_a_line_that_holds_a_nul_byte(void)
{
    static const char trace[] =
        "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":1,"
        "\"operation\":\"read\",\"address_bytes\":0,\"length_bytes\":1,\"result\":0}\0x\n";
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);
    FILE *stream = stream_of(trace, sizeof(trace) - 1U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_TRACE, fsim_trace_replay(device, stream, &summary));
    close_stream(stream);
    assert_summary(&summary, 1U, 0U, 0U, 0U, 0U, 0U);
    fsim_device_destroy(device);
}

/* A valid record padded with trailing blanks to `length` bytes, then the line end. */
static void pad_record(char *line, size_t line_capacity, size_t length)
{
    static const char record[] = "{\"schema_version\":1,\"record_type\":\"flash_operation\","
                                 "\"operation_index\":1,\"operation\":\"read\","
                                 "\"address_bytes\":0,\"length_bytes\":1,\"result\":0}";
    if (length + 2U > line_capacity || length < strlen(record)) {
        TEST_FAIL_MESSAGE("the padded record does not fit its buffer");
    }
    memset(line, ' ', length);
    memcpy(line, record, strlen(record));
    line[length] = '\n';
    line[length + 1U] = '\0';
}

/* The longest line is FSIM_TRACE_LINE_MAX_BYTES bytes; one more byte is refused. */
static void test_replay_accepts_a_line_of_the_longest_length_and_refuses_one_byte_more(void)
{
    char line[FSIM_TRACE_LINE_MAX_BYTES + 3U];
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);

    pad_record(line, sizeof(line), FSIM_TRACE_LINE_MAX_BYTES);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, replay_text(device, line, &summary));
    assert_summary(&summary, 1U, 1U, 1U, 0U, 0U, 0U);
    pad_record(line, sizeof(line), FSIM_TRACE_LINE_MAX_BYTES + 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_TRACE, replay_text(device, line, &summary));
    assert_summary(&summary, 1U, 0U, 0U, 0U, 0U, 0U);
    fsim_device_destroy(device);
}

/* White space between tokens, tabs and a carriage return before the line end are read. */
static void test_replay_reads_white_space_between_tokens_and_a_carriage_return(void)
{
    static const char trace[] =
        "{ \"schema_version\" : 1 ,\t\"record_type\" : \"flash_operation\" , \"operation_index\" : "
        "1 "
        ", \"operation\" : \"read\" , \"address_bytes\" : 0 , \"length_bytes\" : 2 , "
        "\"result\" : 0 }\r\n";
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, replay_text(device, trace, &summary));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    assert_summary(&summary, 1U, 1U, 1U, 0U, 0U, 0U);
    TEST_ASSERT_EQUAL_UINT64(4U, stats.simulated_time_ns);
    fsim_device_destroy(device);
}

/* The last record needs no line end, and a result of -0 is a zero result. */
static void test_replay_reads_a_last_record_without_a_line_end(void)
{
    static const char trace[] =
        "{\"schema_version\":1,\"record_type\":\"flash_operation\",\"operation_index\":1,"
        "\"operation\":\"program\",\"address_bytes\":0,\"length_bytes\":1,\"result\":-0}";
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, replay_text(device, trace, &summary));
    assert_summary(&summary, 1U, 1U, 0U, 1U, 0U, 0U);
    fsim_device_destroy(device);
}

/* The result at the lowest value that a 32-bit status holds is a nonzero result. */
static void test_replay_counts_the_lowest_32_bit_result_as_nonzero(void)
{
    static const char trace[] = RECORD(1, "read", 0, 1, -2147483648);
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, replay_text(device, trace, &summary));
    assert_summary(&summary, 1U, 0U, 0U, 0U, 0U, 1U);
    fsim_device_destroy(device);
}

static void test_replay_reports_an_unreadable_stream_as_an_io_error(void)
{
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);
    FILE *write_only = fopen("/dev/null", "wb");

    if (write_only == NULL) {
        TEST_FAIL_MESSAGE("the write-only stream cannot be opened");
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_IO_ERROR, fsim_trace_replay(device, write_only, &summary));
    close_stream(write_only);
    assert_summary(&summary, 0U, 0U, 0U, 0U, 0U, 0U);
    fsim_device_destroy(device);
}

static void test_replay_refuses_null_arguments_and_clears_the_summary(void)
{
    struct fsim_trace_replay_summary summary = {7U, 7U, 7U, 7U, 7U, 7U};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);
    FILE *stream = stream_of("", 0U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_trace_replay(NULL, stream, &summary));
    assert_summary(&summary, 0U, 0U, 0U, 0U, 0U, 0U);
    summary.record_count = 7U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_trace_replay(device, NULL, &summary));
    assert_summary(&summary, 0U, 0U, 0U, 0U, 0U, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_trace_replay(device, stream, NULL));
    close_stream(stream);
    fsim_device_destroy(device);
}

static void test_result_record_has_the_exact_jsonl_encoding(void)
{
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"trace_replay_result\",\"operation_count\":7,"
        "\"read_count\":2,\"program_count\":2,\"erase_count\":3,\"nonzero_result_count\":0,"
        "\"simulated_time_ns\":378,\"sector_erase_counts\":[0,2,0,1]}\n";
    char text[512];
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);
    FILE *output = tmpfile();

    if (output == NULL) {
        TEST_FAIL_MESSAGE("the output stream cannot be created");
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, replay_text(device, SEVEN_OPERATION_TRACE, &summary));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_trace_write_replay_result(output, device, &summary));
    read_stream_text(output, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING(expected, text);
    close_stream(output);
    fsim_device_destroy(device);
}

/* The sector array holds one element for a device of one sector and the counts that the record
 * carries come from the summary, not from the device. */
static void test_result_record_of_a_one_sector_device_has_a_one_element_array(void)
{
    static const struct fsim_geometry one_sector = {.sector_size_bytes = 4U,
                                                    .sector_count = 1U,
                                                    .read_unit_bytes = 1U,
                                                    .program_unit_bytes = 1U};
    static const char trace[] = RECORD(1, "erase", 0, 4, 0) RECORD(2, "program", 0, 2, -10);
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"trace_replay_result\",\"operation_count\":1,"
        "\"read_count\":0,\"program_count\":0,\"erase_count\":1,\"nonzero_result_count\":1,"
        "\"simulated_time_ns\":100,\"sector_erase_counts\":[1]}\n";
    char text[512];
    struct fsim_trace_replay_summary summary = {0};
    struct fsim_device *device = create_device(&one_sector, &literal_timing);
    FILE *output = tmpfile();

    if (output == NULL) {
        TEST_FAIL_MESSAGE("the output stream cannot be created");
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, replay_text(device, trace, &summary));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_trace_write_replay_result(output, device, &summary));
    read_stream_text(output, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING(expected, text);
    close_stream(output);
    fsim_device_destroy(device);
}

static void test_result_record_refuses_null_arguments_and_writes_nothing(void)
{
    char text[16];
    const struct fsim_trace_replay_summary summary = {0};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);
    FILE *output = tmpfile();

    if (output == NULL) {
        TEST_FAIL_MESSAGE("the output stream cannot be created");
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_trace_write_replay_result(NULL, device, &summary));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_trace_write_replay_result(output, NULL, &summary));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_trace_write_replay_result(output, device, NULL));
    read_stream_text(output, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("", text);
    close_stream(output);
    fsim_device_destroy(device);
}

static void test_result_record_to_a_read_only_stream_reports_an_io_error(void)
{
    const struct fsim_trace_replay_summary summary = {0};
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);
    FILE *read_only = fopen("/dev/null", "rb");

    if (read_only == NULL) {
        TEST_FAIL_MESSAGE("the read-only stream cannot be opened");
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_IO_ERROR,
                          fsim_trace_write_replay_result(read_only, device, &summary));
    close_stream(read_only);
    fsim_device_destroy(device);
}

/* Generated runs. A run draws reads, programs and erases, some of them out of range, on a device
 * and records each operation that completes with the trace writer. The replay of that trace on a
 * device that has run nothing must end with the operation count, the time and the erase counts that
 * the run's own device holds, and with the counts that the recorder kept. */
#define GENERATED_SECTOR_BYTES 32U
#define GENERATED_SECTOR_COUNT 6U
#define GENERATED_DEVICE_BYTES (GENERATED_SECTOR_BYTES * GENERATED_SECTOR_COUNT)
#define GENERATED_REQUESTS     300U
#define GENERATED_RUNS         4U
#define GENERATED_MAX_LENGTH   40U

static const struct fsim_geometry generated_geometry = {.sector_size_bytes = GENERATED_SECTOR_BYTES,
                                                        .sector_count = GENERATED_SECTOR_COUNT,
                                                        .read_unit_bytes = 1U,
                                                        .program_unit_bytes = 1U};

static const uint64_t generated_seeds[] = {UINT64_C(0x20261024), UINT64_C(1),
                                           UINT64_C(0xFFFFFFFFFFFFFFFF)};

struct recorder {
    FILE *stream;
    uint64_t read_count;
    uint64_t program_count;
    uint64_t erase_count;
};

static void record_operation(void *context, uint64_t operation_index,
                             enum fsim_trace_operation operation, uint64_t address_bytes,
                             uint64_t length_bytes)
{
    struct recorder *recorder = context;
    if (fsim_trace_write_flash_operation(recorder->stream, operation_index, operation,
                                         address_bytes, length_bytes,
                                         FSIM_STATUS_OK) != FSIM_STATUS_OK) {
        TEST_FAIL_MESSAGE("the recorder cannot write a record");
    }
    recorder->read_count += operation == FSIM_TRACE_OPERATION_READ ? 1U : 0U;
    recorder->program_count += operation == FSIM_TRACE_OPERATION_PROGRAM ? 1U : 0U;
    recorder->erase_count += operation == FSIM_TRACE_OPERATION_ERASE ? 1U : 0U;
}

/* Issues one drawn request. Its status is not checked: a request that the draw puts out of range is
 * refused and leaves no operation, which the trace does not hold either, so the replay and the run
 * agree whichever the outcome. Returns true when the request was refused. */
static bool issue_request(struct fsim_device *device, struct input_generator *generator)
{
    uint8_t bytes[GENERATED_MAX_LENGTH];
    const uint64_t kind = input_generator_below(generator, 3U);
    const size_t address = (size_t)input_generator_below(generator, GENERATED_DEVICE_BYTES + 8U);
    const size_t length = 1U + (size_t)input_generator_below(generator, GENERATED_MAX_LENGTH);
    enum fsim_status status = FSIM_STATUS_OK;

    for (size_t index = 0U; index < sizeof(bytes); ++index) {
        bytes[index] = (uint8_t)input_generator_next(generator);
    }
    if (kind == 0U) {
        status = fsim_read(device, address, bytes, length);
    } else if (kind == 1U) {
        status = fsim_program(device, address, bytes, length);
    } else {
        status = fsim_erase_sector(device, address / GENERATED_SECTOR_BYTES);
    }
    return status != FSIM_STATUS_OK;
}

/* Draws the timing of a run: 1 to 5 ns per read byte, 1 to 7 ns per program byte and 50 to 149 ns
 * per erase. */
static struct fsim_timing draw_timing(struct input_generator *generator)
{
    struct fsim_timing timing;
    timing.read_ns_per_byte = 1U + input_generator_below(generator, 5U);
    timing.program_ns_per_byte = 1U + input_generator_below(generator, 7U);
    timing.erase_ns_per_sector = 50U + input_generator_below(generator, 100U);
    return timing;
}

static void fail_generated_case(uint64_t seed, size_t run)
{
    char message[64];
    (void)snprintf(message, sizeof(message), "seed 0x%" PRIX64 " run %zu", seed, run);
    TEST_FAIL_MESSAGE(message);
}

/* Compares the replay device with the run device: statistics and the erase count of each sector. */
static bool same_wear_and_time(const struct fsim_device *run_device,
                               const struct fsim_device *replay_device)
{
    struct fsim_stats run_stats = {0U, 0U};
    struct fsim_stats replay_stats = {0U, 0U};
    bool same = fsim_device_get_stats(run_device, &run_stats) == FSIM_STATUS_OK &&
                fsim_device_get_stats(replay_device, &replay_stats) == FSIM_STATUS_OK &&
                run_stats.operation_count == replay_stats.operation_count &&
                run_stats.simulated_time_ns == replay_stats.simulated_time_ns;
    for (size_t sector = 0U; same && sector < GENERATED_SECTOR_COUNT; ++sector) {
        uint64_t run_count = 0U;
        uint64_t replay_count = 1U;
        same = fsim_get_erase_count(run_device, sector, &run_count) == FSIM_STATUS_OK &&
               fsim_get_erase_count(replay_device, sector, &replay_count) == FSIM_STATUS_OK &&
               run_count == replay_count;
    }
    return same;
}

struct generated_classes {
    uint64_t refused_requests;
    uint64_t reads;
    uint64_t programs;
    uint64_t erases;
    uint64_t sectors_erased_twice;
};

/* Runs one generated case and returns its counts through `classes`. */
static void run_generated_case(uint64_t seed, size_t run, struct input_generator *generator,
                               struct generated_classes *classes)
{
    struct recorder recorder = {tmpfile(), 0U, 0U, 0U};
    const struct fsim_timing timing = draw_timing(generator);
    struct fsim_device *run_device = create_device(&generated_geometry, &timing);
    struct fsim_device *replay_device = create_device(&generated_geometry, &timing);
    struct fsim_trace_replay_summary summary = {0};

    if (recorder.stream == NULL || fsim_device_set_operation_observer(
                                       run_device, record_operation, &recorder) != FSIM_STATUS_OK) {
        TEST_FAIL_MESSAGE("the recorder cannot be set up");
    }
    for (size_t request = 0U; request < GENERATED_REQUESTS; ++request) {
        classes->refused_requests += issue_request(run_device, generator) ? 1U : 0U;
    }
    if (fflush(recorder.stream) != 0 || fseek(recorder.stream, 0L, SEEK_SET) != 0 ||
        fsim_trace_replay(replay_device, recorder.stream, &summary) != FSIM_STATUS_OK ||
        !same_wear_and_time(run_device, replay_device) ||
        summary.read_count != recorder.read_count ||
        summary.program_count != recorder.program_count ||
        summary.erase_count != recorder.erase_count ||
        summary.operation_count !=
            recorder.read_count + recorder.program_count + recorder.erase_count ||
        summary.nonzero_result_count != 0U) {
        fail_generated_case(seed, run);
    }
    classes->reads += recorder.read_count;
    classes->programs += recorder.program_count;
    classes->erases += recorder.erase_count;
    for (size_t sector = 0U; sector < GENERATED_SECTOR_COUNT; ++sector) {
        uint64_t erase_count = 0U;
        if (fsim_get_erase_count(run_device, sector, &erase_count) != FSIM_STATUS_OK) {
            fail_generated_case(seed, run);
        }
        classes->sectors_erased_twice += erase_count >= 2U ? 1U : 0U;
    }
    close_stream(recorder.stream);
    fsim_device_destroy(replay_device);
    fsim_device_destroy(run_device);
}

static void test_replay_of_a_recorded_run_reproduces_its_count_time_and_wear_for_seeded_runs(void)
{
    struct generated_classes classes = {0U, 0U, 0U, 0U, 0U};
    for (size_t seed_index = 0U; seed_index < sizeof(generated_seeds) / sizeof(generated_seeds[0]);
         ++seed_index) {
        struct input_generator generator = {generated_seeds[seed_index]};
        for (size_t run = 0U; run < GENERATED_RUNS; ++run) {
            run_generated_case(generated_seeds[seed_index], run, &generator, &classes);
        }
    }
    ASSERT_CLASS_REACHED(classes.refused_requests);
    ASSERT_CLASS_REACHED(classes.reads);
    ASSERT_CLASS_REACHED(classes.programs);
    ASSERT_CLASS_REACHED(classes.erases);
    ASSERT_CLASS_REACHED(classes.sectors_erased_twice);
}

/* Observer that the getter tests attach: it ignores every operation. */
static void ignore_operation(void *context, uint64_t operation_index,
                             enum fsim_trace_operation operation, uint64_t address_bytes,
                             uint64_t length_bytes)
{
    (void)context;
    (void)operation_index;
    (void)operation;
    (void)address_bytes;
    (void)length_bytes;
}

static void test_operation_observer_getter_returns_the_attached_observer_and_context(void)
{
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);
    int marker = 0;
    fsim_operation_observer observer = NULL;
    void *context = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(device, ignore_operation, &marker));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_get_operation_observer(device, &observer, &context));
    TEST_ASSERT_TRUE(observer == ignore_operation);
    TEST_ASSERT_EQUAL_PTR(&marker, context);
    fsim_device_destroy(device);
}

static void test_operation_observer_getter_reports_none_for_a_device_without_an_observer(void)
{
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);
    fsim_operation_observer observer = ignore_operation;
    int marker = 0;
    void *context = &marker;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_get_operation_observer(device, &observer, &context));
    TEST_ASSERT_TRUE(observer == NULL);
    TEST_ASSERT_TRUE(context == NULL);
    fsim_device_destroy(device);
}

static void test_operation_observer_getter_reports_none_once_the_observer_is_detached(void)
{
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);
    int marker = 0;
    fsim_operation_observer observer = ignore_operation;
    void *context = &marker;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_operation_observer(device, ignore_operation, &marker));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(device, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_get_operation_observer(device, &observer, &context));
    TEST_ASSERT_TRUE(observer == NULL);
    TEST_ASSERT_TRUE(context == NULL);
    fsim_device_destroy(device);
}

static void test_operation_observer_getter_refuses_null_arguments(void)
{
    struct fsim_device *device = create_device(&byte_geometry, &literal_timing);
    fsim_operation_observer observer = NULL;
    void *context = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_get_operation_observer(NULL, &observer, &context));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_get_operation_observer(device, NULL, &context));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_get_operation_observer(device, &observer, NULL));
    fsim_device_destroy(device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_replay_applies_each_operation_and_reports_literal_counts_time_and_wear);
    RUN_TEST(test_replay_counts_records_with_a_nonzero_result_and_does_not_apply_them);
    RUN_TEST(test_replay_programs_zero_bytes_whatever_a_read_returned_before);
    RUN_TEST(test_replay_of_an_empty_stream_applies_nothing);
    RUN_TEST(test_replay_accepts_the_last_byte_the_whole_device_and_the_last_sector);
    RUN_TEST(test_replay_refuses_a_range_one_past_the_device_with_out_of_range);
    RUN_TEST(test_replay_refuses_the_largest_address_and_length_without_overflow);
    RUN_TEST(test_replay_refuses_an_erase_that_is_not_one_whole_sector);
    RUN_TEST(test_replay_refuses_a_zero_length_and_a_zero_operation_index);
    RUN_TEST(test_replay_returns_the_alignment_status_of_a_misaligned_operation);
    RUN_TEST(test_replay_returns_the_interrupted_status_of_a_cut_device);
    RUN_TEST(test_replay_returns_the_counter_overflow_status_of_the_clock);
    RUN_TEST(test_replay_refuses_each_malformed_record_with_invalid_trace);
    RUN_TEST(test_replay_refuses_a_line_that_holds_a_nul_byte);
    RUN_TEST(test_replay_accepts_a_line_of_the_longest_length_and_refuses_one_byte_more);
    RUN_TEST(test_replay_reads_white_space_between_tokens_and_a_carriage_return);
    RUN_TEST(test_replay_reads_a_last_record_without_a_line_end);
    RUN_TEST(test_replay_counts_the_lowest_32_bit_result_as_nonzero);
    RUN_TEST(test_replay_reports_an_unreadable_stream_as_an_io_error);
    RUN_TEST(test_replay_refuses_null_arguments_and_clears_the_summary);
    RUN_TEST(test_result_record_has_the_exact_jsonl_encoding);
    RUN_TEST(test_result_record_of_a_one_sector_device_has_a_one_element_array);
    RUN_TEST(test_result_record_refuses_null_arguments_and_writes_nothing);
    RUN_TEST(test_result_record_to_a_read_only_stream_reports_an_io_error);
    RUN_TEST(test_replay_of_a_recorded_run_reproduces_its_count_time_and_wear_for_seeded_runs);
    RUN_TEST(test_operation_observer_getter_returns_the_attached_observer_and_context);
    RUN_TEST(test_operation_observer_getter_reports_none_for_a_device_without_an_observer);
    RUN_TEST(test_operation_observer_getter_reports_none_once_the_observer_is_detached);
    RUN_TEST(test_operation_observer_getter_refuses_null_arguments);
    return UNITY_END();
}
