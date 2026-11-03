#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <unity.h>

#include "engine_fixture.h"
#include "failing_port.h"
#include "flashkv/series.h"

/* The sector header and the records below are literal bytes. Their CRC32C fields were computed
 * outside the engine over the layout that docs/disk-format.md gives for the time-series store. */

static struct fsim_device *test_device;
static uint64_t now_ms;

static const uint8_t erased_header[16] = {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                          0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
static const uint8_t header_sequence_1[16] = {0x46U, 0x4BU, 0x53U, 0x31U, 0x01U, 0x00U,
                                              0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U,
                                              0xBCU, 0x89U, 0xFAU, 0x9CU};
static const uint8_t erased_record[21] = {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                          0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                          0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
static const uint8_t record_sequence_1[21] = {0x01U, 0x00U, 0x00U, 0x00U, 0xE8U, 0x03U, 0x00U,
                                              0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x03U, 0x00U,
                                              0x94U, 0x3FU, 0x30U, 0x59U, 0x61U, 0x62U, 0x63U};
static const uint8_t erased_padding[63] = {
    0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
    0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
    0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
    0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
    0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
static const uint8_t record_sequence_2_at_1000[21] = {
    0x02U, 0x00U, 0x00U, 0x00U, 0xE8U, 0x03U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x03U, 0x00U, 0x75U, 0x5BU, 0x1DU, 0xB9U, 0x61U, 0x62U, 0x63U};
static const uint8_t record_sequence_2_at_1001[21] = {
    0x02U, 0x00U, 0x00U, 0x00U, 0xE9U, 0x03U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x03U, 0x00U, 0x10U, 0x63U, 0xCFU, 0x89U, 0x61U, 0x62U, 0x63U};
static const uint8_t header_sequence_2[16] = {0x46U, 0x4BU, 0x53U, 0x31U, 0x01U, 0x00U,
                                              0x00U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U,
                                              0x85U, 0x00U, 0xD8U, 0xFEU};
static const uint8_t header_sequence_3[16] = {0x46U, 0x4BU, 0x53U, 0x31U, 0x01U, 0x00U,
                                              0x00U, 0x00U, 0x03U, 0x00U, 0x00U, 0x00U,
                                              0x3DU, 0xAAU, 0x9DU, 0x23U};
static const uint8_t record_sequence_50_at_2000[21] = {
    0x32U, 0x00U, 0x00U, 0x00U, 0xD0U, 0x07U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x03U, 0x00U, 0x17U, 0x56U, 0x42U, 0xCBU, 0x61U, 0x62U, 0x63U};
static const uint8_t record_sequence_99_at_2000[21] = {
    0x63U, 0x00U, 0x00U, 0x00U, 0xD0U, 0x07U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x03U, 0x00U, 0x8AU, 0xDAU, 0xC3U, 0xC6U, 0x61U, 0x62U, 0x63U};
static const uint8_t record_sequence_3_at_1002[21] = {
    0x03U, 0x00U, 0x00U, 0x00U, 0xEAU, 0x03U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x03U, 0x00U, 0xE0U, 0xF7U, 0x5DU, 0x87U, 0x61U, 0x62U, 0x63U};
static const uint8_t record_sequence_2_at_1002[21] = {
    0x02U, 0x00U, 0x00U, 0x00U, 0xEAU, 0x03U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x03U, 0x00U, 0xBFU, 0x2BU, 0xB9U, 0xD8U, 0x61U, 0x62U, 0x63U};
static const uint8_t record_sequence_49_at_1048[21] = {
    0x31U, 0x00U, 0x00U, 0x00U, 0x18U, 0x04U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x03U, 0x00U, 0x6BU, 0x64U, 0x64U, 0xEFU, 0x61U, 0x62U, 0x63U};
static const uint8_t record_sequence_51_at_2001[21] = {
    0x33U, 0x00U, 0x00U, 0x00U, 0xD1U, 0x07U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x03U, 0x00U, 0x2DU, 0xB2U, 0x74U, 0xA4U, 0x61U, 0x62U, 0x63U};
static const uint8_t record_sequence_49_at_2000[21] = {
    0x31U, 0x00U, 0x00U, 0x00U, 0xD0U, 0x07U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x03U, 0x00U, 0xF6U, 0x32U, 0x6FU, 0x2BU, 0x61U, 0x62U, 0x63U};
static const uint8_t data_abc[3] = {0x61U, 0x62U, 0x63U};

void setUp(void)
{
    test_device = NULL;
    now_ms = 0U;
}

void tearDown(void)
{
    if (test_device != NULL) {
        fsim_device_destroy(test_device);
        test_device = NULL;
    }
}

static enum fkv_status fixed_clock(void *context, uint64_t *time_ms_out)
{
    (void)context;
    *time_ms_out = now_ms;
    return FKV_OK;
}

static enum fkv_status failing_clock(void *context, uint64_t *time_ms_out)
{
    (void)context;
    *time_ms_out = UINT64_C(999);
    return FKV_CLOCK_ERROR;
}

/* Creates the test device of sector_count sectors of 4096 bytes and program_unit_bytes. */
static void create_device(size_t sector_count, size_t program_unit_bytes)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4096U,
                                           .sector_count = sector_count,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = program_unit_bytes};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
}

/* Opens a series on the test device through its plain port, with the clock of time. */
static enum fkv_status open_series(struct fkv_series *series, const struct fkv_time_port *time)
{
    struct fkv_flash_port port = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    return fkv_series_open(series, &port, time);
}

static void test_series_first_append_writes_the_sector_header_and_the_record_as_literal_bytes(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 1U);
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 0U, header_sequence_1, sizeof(header_sequence_1));
    fixture_expect_flash(test_device, 16U, record_sequence_1, sizeof(record_sequence_1));
}

/* The program and erase operations that a device reports to its observer, in order, up to four of
 * them. Reads are not recorded. */
struct operation_record {
    enum fsim_trace_operation kinds[4];
    uint64_t address_bytes[4];
    uint64_t length_bytes[4];
    uint64_t count;
};

static void record_operation(void *context, uint64_t operation_index,
                             enum fsim_trace_operation operation, uint64_t address_bytes,
                             uint64_t length_bytes)
{
    struct operation_record *record = context;
    size_t index = 0U;

    (void)operation_index;
    if (operation == FSIM_TRACE_OPERATION_READ) {
        return;
    }
    index = (size_t)record->count;
    if (index < 4U) {
        record->kinds[index] = operation;
        record->address_bytes[index] = address_bytes;
        record->length_bytes[index] = length_bytes;
    }
    record->count += 1U;
}

static void test_series_first_append_erases_sector_zero_before_its_header(void)
{
    /* The open of a fresh device reads the eight sector headers. The first append then erases
     * sector 0, programs its header at offset 0, and programs slot 0 at offset 16. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;
    struct operation_record record = {0};

    create_device(4U, 1U);
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_set_operation_observer(test_device, record_operation, &record));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    TEST_ASSERT_EQUAL_UINT64(3U, record.count);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_ERASE, record.kinds[0]);
    TEST_ASSERT_EQUAL_UINT64(0U, record.address_bytes[0]);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_PROGRAM, record.kinds[1]);
    TEST_ASSERT_EQUAL_UINT64(0U, record.address_bytes[1]);
    TEST_ASSERT_EQUAL_UINT64(16U, record.length_bytes[1]);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_PROGRAM, record.kinds[2]);
    TEST_ASSERT_EQUAL_UINT64(16U, record.address_bytes[2]);
    TEST_ASSERT_EQUAL_UINT64(82U, record.length_bytes[2]);
}

static void test_series_open_erases_and_reprograms_an_empty_active_sector(void)
{
    /* Sector 2 holds a valid header and no record. The open erases that sector and programs its
     * header again with the same sequence number. It writes nothing else. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;
    struct operation_record record = {0};

    create_device(4U, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(test_device, 8192U, header_sequence_1,
                                                       sizeof(header_sequence_1)));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_set_operation_observer(test_device, record_operation, &record));
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL_UINT64(2U, record.count);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_ERASE, record.kinds[0]);
    TEST_ASSERT_EQUAL_UINT64(8192U, record.address_bytes[0]);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_PROGRAM, record.kinds[1]);
    TEST_ASSERT_EQUAL_UINT64(8192U, record.address_bytes[1]);
    TEST_ASSERT_EQUAL_UINT64(16U, record.length_bytes[1]);
    fixture_expect_flash(test_device, 8192U, header_sequence_1, sizeof(header_sequence_1));
}

static void test_series_second_open_writes_nothing_past_a_torn_slot_before_the_copy(void)
{
    /* Record 1 is in slot 0. The append of record 2 is torn in slot 1. The torn program draws 0,
     * which completes no program unit before the interrupted one, and then state 2, unstable, for
     * each of the seven eligible 1 to 0 transitions of byte 0 of the sequence number 2: bits 0 and
     * 2 to 7. The first open draws 1 for the seven unstable bits, so slot 1 reads as erased, and it
     * copies record 1 into slot 2, at offset 16 + 2 * 82 = 180. The second open draws 0 for the
     * seven bits, so slot 1 reads as torn. The torn slot must not hide the copy, so the second open
     * writes nothing. */
    const uint32_t torn_choices[8] = {0U, 2U, 2U, 2U, 2U, 2U, 2U, 2U};
    const uint32_t read_choices[14] = {1U, 1U, 1U, 1U, 1U, 1U, 1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;
    struct fsim_stats stats = {0};
    struct operation_record first_open = {0};
    struct operation_record second_open = {0};
    struct choice_driver *torn = NULL;
    struct choice_driver *reads = NULL;
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;

    create_device(4U, 1U);
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(torn_choices, 8U, &torn));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              test_device, stats.operation_count + 1U, torn));
    now_ms = UINT64_C(1001);
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL(CHOICE_STATUS_OK, choice_create_replay(read_choices, 14U, &reads));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(test_device, reads));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              test_device, record_operation, &first_open));
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL_UINT64(1U, first_open.count);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_PROGRAM, first_open.kinds[0]);
    TEST_ASSERT_EQUAL_UINT64(180U, first_open.address_bytes[0]);
    TEST_ASSERT_EQUAL_UINT64(82U, first_open.length_bytes[0]);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              test_device, record_operation, &second_open));
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL_UINT64(0U, second_open.count);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_get_recorded(reads, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(14U, recorded_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(read_choices, recorded, 14U);
    choice_driver_destroy(reads);
    choice_driver_destroy(torn);
}

static void test_series_newest_time_ms_is_zero_for_an_empty_series(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0), fkv_series_newest_time_ms(&series));
}

static void test_series_newest_time_ms_is_the_time_of_the_newest_record(void)
{
    /* The getter follows each append, and after a reopen it reads the newest record from flash. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 1U);
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(1000), fkv_series_newest_time_ms(&series));
    now_ms = UINT64_C(1001);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(1001), fkv_series_newest_time_ms(&series));
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(1001), fkv_series_newest_time_ms(&series));
}

static void test_series_append_pads_the_record_to_the_program_unit_with_erased_bytes(void)
{
    /* With a program unit of 4 bytes the record slot is 84 bytes, so the record of 21 bytes at
     * offset 16 is followed by 63 erased bytes, up to offset 100. The header is 16 bytes. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 4U);
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 0U, header_sequence_1, sizeof(header_sequence_1));
    fixture_expect_flash(test_device, 16U, record_sequence_1, sizeof(record_sequence_1));
    fixture_expect_flash(test_device, 37U, erased_padding, sizeof(erased_padding));
}

static void test_series_append_refuses_data_above_sixty_four_bytes_and_writes_nothing(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    const uint8_t too_long[65] = {0U};
    struct fkv_series series;

    create_device(4U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_series_append(&series, too_long, sizeof(too_long)));
    fixture_expect_flash(test_device, 0U, erased_header, sizeof(erased_header));
    fixture_expect_flash(test_device, 16U, erased_record, sizeof(erased_record));
}

static void test_series_append_refuses_a_clock_error_and_writes_nothing(void)
{
    const struct fkv_time_port time = {NULL, failing_clock};
    struct fkv_series series;

    create_device(4U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_CLOCK_ERROR, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 0U, erased_header, sizeof(erased_header));
}

/* Fails the header program and then the slot program of the first append. The erase of sector 0,
 * which comes first, is call 1, so the header is call 2 and the slot is call 3. Each failure
 * returns FKV_FLASH_ERROR. The header that programs before the slot stays on flash. */
static void test_series_append_returns_flash_error_when_its_header_or_slot_program_fails(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct failing_port_state header_state = {0};
    struct failing_port_state slot_state = {0};
    struct fkv_flash_port normal = {0};
    struct fkv_series series;

    create_device(4U, 1U);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &normal));
    const struct fkv_flash_port header_port = failing_port_wrap(&header_state, &normal);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_open(&series, &header_port, &time));
    header_state.calls = 0U;
    header_state.fail_call_number = 2U;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 0U, erased_header, sizeof(erased_header));

    const struct fkv_flash_port slot_port = failing_port_wrap(&slot_state, &normal);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_open(&series, &slot_port, &time));
    slot_state.calls = 0U;
    slot_state.fail_call_number = 3U;
    TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 0U, header_sequence_1, sizeof(header_sequence_1));
    fixture_expect_flash(test_device, 16U, erased_record, sizeof(erased_record));
}

static void test_series_open_accepts_two_sectors_as_the_smallest_ring(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(2U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
}

static void test_series_open_refuses_one_sector(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(1U, 1U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, open_series(&series, &time));
}

static void test_series_open_refuses_a_port_without_a_clock_and_writes_nothing(void)
{
    /* The header has the magic of a series sector and a CRC that does not match, so the open would
     * erase it if it went on. */
    const uint8_t torn_header[16] = {0x46U, 0x4BU, 0x53U, 0x31U, 0x01U, 0x00U, 0x00U, 0x00U,
                                     0x01U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const struct fkv_time_port time = {NULL, NULL};
    struct fkv_series series;

    create_device(4U, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_program(test_device, 0U, torn_header, sizeof(torn_header)));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, open_series(&series, &time));
    fixture_expect_flash(test_device, 0U, torn_header, sizeof(torn_header));
}

static void test_series_open_refuses_a_program_unit_of_zero_bytes(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_flash_port port = {0};
    struct fkv_series series;

    create_device(4U, 1U);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &port));
    port.program_unit_bytes = 0U;
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_series_open(&series, &port, &time));
}

static void test_series_open_accepts_a_program_unit_of_sixteen_bytes(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 16U);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
}

static void test_series_open_refuses_a_program_unit_above_sixteen_bytes(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 32U);
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, open_series(&series, &time));
}

/* Creates the test device and appends the records of times 1000 and 1001 to a series on it. */
static void create_two_records(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 1U);
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    now_ms = UINT64_C(1001);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
}

static void test_series_open_resumes_in_a_sector_that_holds_only_a_header(void)
{
    /* Sector 2 starts at byte 8192 of the device, whose sectors are 4096 bytes. Its header is valid
     * and no slot is programmed. The open erases the sector and programs its header again, so the
     * first record goes into slot 0, at offset 8192 + 16 = 8208. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(test_device, 8192U, header_sequence_1,
                                                       sizeof(header_sequence_1)));
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 8208U, record_sequence_1, sizeof(record_sequence_1));
}

static void test_series_open_copies_the_last_valid_record_past_the_skipped_slot(void)
{
    /* The second record is the last non-empty slot. The open skips slot 2, at offset 180, and
     * copies the second record into slot 3, at offset 262. The next record takes slot 4, at offset
     * 344. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_two_records();
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    fixture_expect_flash(test_device, 180U, erased_record, sizeof(erased_record));
    fixture_expect_flash(test_device, 262U, record_sequence_2_at_1001,
                         sizeof(record_sequence_2_at_1001));
    now_ms = UINT64_C(1002);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 344U, record_sequence_3_at_1002,
                         sizeof(record_sequence_3_at_1002));
}

static void test_series_open_resumes_after_a_torn_record_past_the_skipped_slot(void)
{
    /* The second record is torn: its first 10 bytes are programmed at offset 98, and its data
     * length is still erased, so the slot does not parse. The open skips slot 2, and the next
     * record takes slot 3, at offset 262, with sequence number 2, because the torn record is not
     * counted. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 1U);
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_program(test_device, 98U, record_sequence_2_at_1001, 10U));
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    fixture_expect_flash(test_device, 180U, erased_record, sizeof(erased_record));
    now_ms = UINT64_C(1002);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 262U, record_sequence_2_at_1002,
                         sizeof(record_sequence_2_at_1002));
}

static void test_series_open_takes_the_next_sector_when_the_active_sector_has_no_room(void)
{
    /* The 49 records fill the first sector. The last record is in slot 48, and the skipped slot
     * would be slot 49, past the end of the sector. The open takes sector 1, starts it with sector
     * sequence 2, and copies the last record into its slot 0, at offset 4112. The next record takes
     * slot 1, at offset 4194. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    for (size_t index = 0U; index < 49U; ++index) {
        now_ms = UINT64_C(1000) + (uint64_t)index;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    }
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    fixture_expect_flash(test_device, 4096U, header_sequence_2, sizeof(header_sequence_2));
    fixture_expect_flash(test_device, 4112U, record_sequence_49_at_1048,
                         sizeof(record_sequence_49_at_1048));
    now_ms = UINT64_C(2000);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 4194U, record_sequence_50_at_2000,
                         sizeof(record_sequence_50_at_2000));
}

static void test_series_open_erases_a_sector_whose_header_is_torn(void)
{
    /* Five bytes of a header are programmed at the start of sector 1. The header does not parse, so
     * the open erases the sector. With no valid sector, the first record starts sector 0. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(test_device, 4096U, header_sequence_2, 5U));
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    fixture_expect_flash(test_device, 4096U, erased_header, sizeof(erased_header));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 0U, header_sequence_1, sizeof(header_sequence_1));
    fixture_expect_flash(test_device, 16U, record_sequence_1, sizeof(record_sequence_1));
}

/* Fails each flash call that the open of a series of two records makes, in turn. Each failure
 * returns FKV_FLASH_ERROR. The number of calls is counted on a device of its own. */
static void test_series_open_returns_flash_error_at_any_flash_call_of_the_scan(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct failing_port_state state = {0};
    struct fkv_flash_port normal = {0};
    struct fkv_series series;
    size_t open_calls = 0U;

    create_two_records();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &normal));
    const struct fkv_flash_port counting = failing_port_wrap(&state, &normal);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_open(&series, &counting, &time));
    open_calls = state.calls;
    fsim_device_destroy(test_device);
    test_device = NULL;

    for (size_t fail_call = 1U; fail_call <= open_calls; ++fail_call) {
        create_two_records();
        TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &normal));
        const struct fkv_flash_port port = failing_port_wrap(&state, &normal);
        state.fail_call_number = fail_call;
        TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_series_open(&series, &port, &time));
        fsim_device_destroy(test_device);
        test_device = NULL;
    }
}

/* Fails each of the four sector header reads of the open in turn. Each failure returns
 * FKV_FLASH_ERROR. */
static void test_series_open_returns_flash_error_at_any_sector_header_read(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct failing_port_state state = {0};
    struct fkv_flash_port normal = {0};
    struct fkv_series series;

    create_device(4U, 1U);
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &normal));
    for (size_t fail_call = 1U; fail_call <= 4U; ++fail_call) {
        const struct fkv_flash_port port = failing_port_wrap(&state, &normal);
        state.fail_call_number = fail_call;
        TEST_ASSERT_EQUAL(FKV_FLASH_ERROR, fkv_series_open(&series, &port, &time));
    }
}

static void test_series_append_writes_each_record_into_the_next_slot_of_the_active_sector(void)
{
    /* The second slot starts one slot of 82 bytes after the first, at offset 16 + 82 = 98. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 1U);
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    now_ms = UINT64_C(1001);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 16U, record_sequence_1, sizeof(record_sequence_1));
    fixture_expect_flash(test_device, 98U, record_sequence_2_at_1001,
                         sizeof(record_sequence_2_at_1001));
}

static void test_series_append_accepts_a_time_equal_to_the_newest(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 1U);
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 98U, record_sequence_2_at_1000,
                         sizeof(record_sequence_2_at_1000));
}

static void test_series_append_refuses_a_time_before_the_newest_and_writes_nothing(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 1U);
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    now_ms = UINT64_C(999);
    TEST_ASSERT_EQUAL(FKV_OUT_OF_ORDER, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 98U, erased_record, sizeof(erased_record));
}

static void test_series_append_moves_to_the_next_sector_when_the_active_sector_is_full(void)
{
    /* A sector of 4096 bytes holds (4096 - 16) / 82 = 49 slots. The 50th record starts the second
     * sector, whose header takes sector sequence 2 and whose first slot is at offset 4096 + 16. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    for (size_t index = 0U; index < 49U; ++index) {
        now_ms = UINT64_C(1000) + (uint64_t)index;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    }
    now_ms = UINT64_C(2000);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 4096U, header_sequence_2, sizeof(header_sequence_2));
    fixture_expect_flash(test_device, 4112U, record_sequence_50_at_2000,
                         sizeof(record_sequence_50_at_2000));
}

static void test_series_append_wraps_to_the_first_sector_and_erases_its_records(void)
{
    /* Two sectors hold 98 records. The 99th record erases the first sector, whose header takes
     * sector sequence 3, and its record goes into slot 0. The record of slot 1, sequence 2, is
     * gone. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(2U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    for (size_t index = 0U; index < 98U; ++index) {
        now_ms = UINT64_C(1000) + (uint64_t)index;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    }
    now_ms = UINT64_C(2000);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 0U, header_sequence_3, sizeof(header_sequence_3));
    fixture_expect_flash(test_device, 16U, record_sequence_99_at_2000,
                         sizeof(record_sequence_99_at_2000));
    fixture_expect_flash(test_device, 98U, erased_record, sizeof(erased_record));
}

static void test_series_open_resumes_in_the_newest_sector_of_the_ring(void)
{
    /* The 49 records of sector 0 are followed by the 50th record in sector 1, which is the newest
     * sector. The open takes sector 1, skips its slot 1, and copies the 50th record into slot 2, at
     * offset 4096 + 16 + 2 * 82 = 4276. The next record takes slot 3, at offset 4358. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(2U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    for (size_t index = 0U; index < 49U; ++index) {
        now_ms = UINT64_C(1000) + (uint64_t)index;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    }
    now_ms = UINT64_C(2000);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    fixture_expect_flash(test_device, 4276U, record_sequence_50_at_2000,
                         sizeof(record_sequence_50_at_2000));
    now_ms = UINT64_C(2001);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 4358U, record_sequence_51_at_2001,
                         sizeof(record_sequence_51_at_2001));
}

static void test_series_append_after_open_refuses_a_time_before_the_newest_record(void)
{
    /* The newest record is at time 1001. After the open, an append at time 1000 is refused, and it
     * writes nothing into the slot after the copy, at offset 344. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_two_records();
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OUT_OF_ORDER, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 344U, erased_record, sizeof(erased_record));
}

static void test_series_open_takes_the_next_sector_when_a_torn_record_fills_the_sector(void)
{
    /* The 48 records fill slots 0 to 47. The 49th record is torn in slot 48, the last slot, at
     * offset 16 + 48 * 82 = 3952: its first 10 bytes are programmed. The skipped slot would be past
     * the end of the sector, so the open takes sector 1 and starts it with sector sequence 2. The
     * torn record is not copied, and the next record takes slot 0 of sector 1, at offset 4112, with
     * sequence 49. */
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;

    create_device(4U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    for (size_t index = 0U; index < 48U; ++index) {
        now_ms = UINT64_C(1000) + (uint64_t)index;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_program(test_device, 3952U, record_sequence_49_at_1048, 10U));
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    fixture_expect_flash(test_device, 4096U, header_sequence_2, sizeof(header_sequence_2));
    now_ms = UINT64_C(2000);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    fixture_expect_flash(test_device, 4112U, record_sequence_49_at_2000,
                         sizeof(record_sequence_49_at_2000));
}

/* Reads the next record after the cursor and checks its sequence number, timestamp and data. */
static void expect_read_entry(const struct fkv_series *series, struct fkv_series_cursor *cursor,
                              uint64_t cutoff_ms, uint32_t sequence, uint64_t timestamp_ms)
{
    struct fkv_series_entry entry = {0U, 0U, 0U};
    uint8_t data[sizeof(data_abc)] = {0U};

    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_series_read_next(series, cursor, cutoff_ms, &entry, data, sizeof(data)));
    TEST_ASSERT_EQUAL_UINT32(sequence, entry.sequence);
    TEST_ASSERT_EQUAL_UINT64(timestamp_ms, entry.timestamp_ms);
    TEST_ASSERT_EQUAL(sizeof(data_abc), entry.data_length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(data_abc, data, sizeof(data_abc));
}

/* Checks that no record is left after the cursor. */
static void expect_not_found(const struct fkv_series *series, struct fkv_series_cursor *cursor,
                             uint64_t cutoff_ms)
{
    struct fkv_series_entry entry = {0U, 0U, 0U};
    uint8_t data[sizeof(data_abc)] = {0U};

    TEST_ASSERT_EQUAL(FKV_NOT_FOUND,
                      fkv_series_read_next(series, cursor, cutoff_ms, &entry, data, sizeof(data)));
}

static void test_series_read_next_returns_the_records_in_sequence_order(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;
    struct fkv_series_cursor cursor = {0U, 0U, 0U, false};

    create_device(4U, 1U);
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    for (uint64_t timestamp_ms = 1000U; timestamp_ms <= 1002U; ++timestamp_ms) {
        now_ms = timestamp_ms;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    }
    expect_read_entry(&series, &cursor, 0U, 1U, 1000U);
    expect_read_entry(&series, &cursor, 0U, 2U, 1001U);
    expect_read_entry(&series, &cursor, 0U, 3U, 1002U);
    expect_not_found(&series, &cursor, 0U);
}

static void test_series_read_next_moves_the_cursor_past_the_returned_slot(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;
    struct fkv_series_cursor cursor = {0U, 0U, 0U, false};

    create_device(4U, 1U);
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    expect_read_entry(&series, &cursor, 0U, 1U, 1000U);
    /* Record 1 is at slot 0 of sector 1, so the cursor moves to slot 1. */
    TEST_ASSERT_EQUAL_UINT32(1U, cursor.sector_sequence);
    TEST_ASSERT_EQUAL_UINT(1U, cursor.slot);
    TEST_ASSERT_EQUAL_UINT32(1U, cursor.last_sequence);
    TEST_ASSERT_TRUE(cursor.has_last);
}

static void test_series_read_next_reads_the_records_of_both_sectors_in_sequence_order(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;
    struct fkv_series_cursor cursor = {0U, 0U, 0U, false};

    create_device(2U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    for (uint64_t index = 0U; index < 50U; ++index) {
        now_ms = UINT64_C(1000) + index;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    }
    for (uint32_t sequence = 1U; sequence <= 50U; ++sequence) {
        expect_read_entry(&series, &cursor, 0U, sequence, UINT64_C(1000) + sequence - 1U);
    }
    expect_not_found(&series, &cursor, 0U);
}

static void test_series_read_next_skips_the_records_before_the_cutoff(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;
    struct fkv_series_cursor cursor = {0U, 0U, 0U, false};

    create_device(4U, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    for (uint64_t timestamp_ms = 1000U; timestamp_ms <= 1002U; ++timestamp_ms) {
        now_ms = timestamp_ms;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    }
    expect_read_entry(&series, &cursor, 1001U, 2U, 1001U);
    expect_read_entry(&series, &cursor, 1001U, 3U, 1002U);
    expect_not_found(&series, &cursor, 1001U);
}

static void test_series_read_next_leaves_the_cursor_when_the_buffer_is_too_small(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;
    struct fkv_series_cursor cursor = {0U, 0U, 0U, false};
    struct fkv_series_entry entry = {0U, 0U, 0U};
    uint8_t small[2] = {0U};

    create_device(4U, 1U);
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    TEST_ASSERT_EQUAL(FKV_BUFFER_TOO_SMALL,
                      fkv_series_read_next(&series, &cursor, 0U, &entry, small, sizeof(small)));
    TEST_ASSERT_EQUAL_UINT32(0U, cursor.sector_sequence);
    TEST_ASSERT_EQUAL_UINT(0U, cursor.slot);
    TEST_ASSERT_FALSE(cursor.has_last);
    expect_read_entry(&series, &cursor, 0U, 1U, 1000U);
}

static void test_series_read_next_returns_each_sequence_number_once_after_a_copy(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;
    struct fkv_series_cursor cursor = {0U, 0U, 0U, false};

    create_two_records();
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    expect_read_entry(&series, &cursor, 0U, 1U, 1000U);
    expect_read_entry(&series, &cursor, 0U, 2U, 1001U);
    expect_not_found(&series, &cursor, 0U);
}

static void test_series_read_next_returns_a_record_appended_after_the_end_was_reached(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct fkv_series series;
    struct fkv_series_cursor cursor = {0U, 0U, 0U, false};

    create_device(4U, 1U);
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    expect_read_entry(&series, &cursor, 0U, 1U, 1000U);
    expect_not_found(&series, &cursor, 0U);
    now_ms = UINT64_C(1001);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    expect_read_entry(&series, &cursor, 0U, 2U, 1001U);
    expect_not_found(&series, &cursor, 0U);
}

/* Fails each flash call of one read in turn. Each failure returns FKV_FLASH_ERROR and leaves the
 * cursor where it was. The number of calls of one read is counted first. */
static void test_series_read_next_returns_flash_error_at_any_read(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    struct failing_port_state state = {0};
    struct fkv_flash_port normal = {0};
    struct fkv_series series;
    struct fkv_series_cursor cursor = {0U, 0U, 0U, false};
    struct fkv_series_entry entry = {0U, 0U, 0U};
    uint8_t data[sizeof(data_abc)] = {0U};
    size_t read_calls = 0U;

    create_two_records();
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &normal));
    const struct fkv_flash_port port = failing_port_wrap(&state, &normal);
    TEST_ASSERT_EQUAL(FKV_OK, fkv_series_open(&series, &port, &time));
    state.calls = 0U;
    TEST_ASSERT_EQUAL(FKV_OK,
                      fkv_series_read_next(&series, &cursor, 0U, &entry, data, sizeof(data)));
    read_calls = state.calls;
    cursor = (struct fkv_series_cursor){0U, 0U, 0U, false};
    // The port wrapper counts the calls through a function pointer, which cppcheck does not follow.
    // cppcheck-suppress unsignedLessThanZero
    for (size_t fail_call = 1U; fail_call <= read_calls; ++fail_call) {
        state.calls = 0U;
        state.fail_call_number = fail_call;
        TEST_ASSERT_EQUAL(FKV_FLASH_ERROR,
                          fkv_series_read_next(&series, &cursor, 0U, &entry, data, sizeof(data)));
        TEST_ASSERT_EQUAL_UINT32(0U, cursor.sector_sequence);
        TEST_ASSERT_FALSE(cursor.has_last);
    }
}

static void test_series_time_retention_cutoff_is_the_time_less_the_period(void)
{
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(4000),
                             fkv_series_time_retention_cutoff(UINT64_C(5000), UINT64_C(1000)));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(1),
                             fkv_series_time_retention_cutoff(UINT64_C(5000), UINT64_C(4999)));
    TEST_ASSERT_EQUAL_UINT64(
        UINT64_C(1729996400123),
        fkv_series_time_retention_cutoff(UINT64_C(1730000000123), UINT64_C(3600000)));
}

static void test_series_time_retention_cutoff_is_zero_when_retention_is_off(void)
{
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0),
                             fkv_series_time_retention_cutoff(UINT64_C(5000), UINT64_C(0)));
}

static void test_series_time_retention_cutoff_is_zero_when_the_period_reaches_time_zero(void)
{
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0),
                             fkv_series_time_retention_cutoff(UINT64_C(5000), UINT64_C(5000)));
    TEST_ASSERT_EQUAL_UINT64(UINT64_C(0),
                             fkv_series_time_retention_cutoff(UINT64_C(5000), UINT64_C(5001)));
}

static void test_series_time_retention_cutoff_at_the_top_of_the_range(void)
{
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX - 1U,
                             fkv_series_time_retention_cutoff(UINT64_MAX, UINT64_C(1)));
}

/* Sixteen appends of 3 bytes on three sectors of 512 bytes, which hold six slots each, fill two
 * sectors and leave the third with four records, the last at slot 3. The first open writes its skip
 * and its copy into slots 4 and 5 of that sector. The second open then finds no room for another
 * skip and copy, and it starts the next sector, which erases the oldest sector. Two opens with no
 * append between them must read the same sixteen records. */
static void test_series_open_twice_without_an_append_reads_the_same_records(void)
{
    const struct fkv_time_port time = {NULL, fixed_clock};
    const struct fsim_geometry geometry = {.sector_size_bytes = 512U,
                                           .sector_count = 3U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    struct fkv_series series;
    struct fkv_series_cursor cursor = {0U, 0U, 0U, false};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    now_ms = UINT64_C(1000);
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    for (uint64_t timestamp_ms = 1000U; timestamp_ms <= 1015U; ++timestamp_ms) {
        now_ms = timestamp_ms;
        TEST_ASSERT_EQUAL(FKV_OK, fkv_series_append(&series, data_abc, sizeof(data_abc)));
    }
    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    for (uint32_t sequence = 1U; sequence <= 16U; ++sequence) {
        expect_read_entry(&series, &cursor, 0U, sequence, UINT64_C(999) + sequence);
    }
    expect_not_found(&series, &cursor, 0U);

    TEST_ASSERT_EQUAL(FKV_OK, open_series(&series, &time));
    cursor = (struct fkv_series_cursor){0U, 0U, 0U, false};
    for (uint32_t sequence = 1U; sequence <= 16U; ++sequence) {
        expect_read_entry(&series, &cursor, 0U, sequence, UINT64_C(999) + sequence);
    }
    expect_not_found(&series, &cursor, 0U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_series_first_append_writes_the_sector_header_and_the_record_as_literal_bytes);
    RUN_TEST(test_series_first_append_erases_sector_zero_before_its_header);
    RUN_TEST(test_series_open_erases_and_reprograms_an_empty_active_sector);
    RUN_TEST(test_series_second_open_writes_nothing_past_a_torn_slot_before_the_copy);
    RUN_TEST(test_series_newest_time_ms_is_zero_for_an_empty_series);
    RUN_TEST(test_series_newest_time_ms_is_the_time_of_the_newest_record);
    RUN_TEST(test_series_append_pads_the_record_to_the_program_unit_with_erased_bytes);
    RUN_TEST(test_series_append_refuses_data_above_sixty_four_bytes_and_writes_nothing);
    RUN_TEST(test_series_append_refuses_a_clock_error_and_writes_nothing);
    RUN_TEST(test_series_append_returns_flash_error_when_its_header_or_slot_program_fails);
    RUN_TEST(test_series_open_accepts_two_sectors_as_the_smallest_ring);
    RUN_TEST(test_series_open_refuses_one_sector);
    RUN_TEST(test_series_open_refuses_a_port_without_a_clock_and_writes_nothing);
    RUN_TEST(test_series_open_refuses_a_program_unit_of_zero_bytes);
    RUN_TEST(test_series_open_accepts_a_program_unit_of_sixteen_bytes);
    RUN_TEST(test_series_open_refuses_a_program_unit_above_sixteen_bytes);
    RUN_TEST(test_series_open_resumes_in_a_sector_that_holds_only_a_header);
    RUN_TEST(test_series_open_copies_the_last_valid_record_past_the_skipped_slot);
    RUN_TEST(test_series_open_resumes_after_a_torn_record_past_the_skipped_slot);
    RUN_TEST(test_series_open_takes_the_next_sector_when_the_active_sector_has_no_room);
    RUN_TEST(test_series_open_erases_a_sector_whose_header_is_torn);
    RUN_TEST(test_series_open_returns_flash_error_at_any_flash_call_of_the_scan);
    RUN_TEST(test_series_open_resumes_in_the_newest_sector_of_the_ring);
    RUN_TEST(test_series_append_after_open_refuses_a_time_before_the_newest_record);
    RUN_TEST(test_series_open_takes_the_next_sector_when_a_torn_record_fills_the_sector);
    RUN_TEST(test_series_read_next_returns_the_records_in_sequence_order);
    RUN_TEST(test_series_read_next_moves_the_cursor_past_the_returned_slot);
    RUN_TEST(test_series_read_next_reads_the_records_of_both_sectors_in_sequence_order);
    RUN_TEST(test_series_read_next_skips_the_records_before_the_cutoff);
    RUN_TEST(test_series_read_next_leaves_the_cursor_when_the_buffer_is_too_small);
    RUN_TEST(test_series_read_next_returns_each_sequence_number_once_after_a_copy);
    RUN_TEST(test_series_read_next_returns_a_record_appended_after_the_end_was_reached);
    RUN_TEST(test_series_read_next_returns_flash_error_at_any_read);
    RUN_TEST(test_series_open_returns_flash_error_at_any_sector_header_read);
    RUN_TEST(test_series_append_writes_each_record_into_the_next_slot_of_the_active_sector);
    RUN_TEST(test_series_append_accepts_a_time_equal_to_the_newest);
    RUN_TEST(test_series_append_refuses_a_time_before_the_newest_and_writes_nothing);
    RUN_TEST(test_series_append_moves_to_the_next_sector_when_the_active_sector_is_full);
    RUN_TEST(test_series_append_wraps_to_the_first_sector_and_erases_its_records);
    RUN_TEST(test_series_time_retention_cutoff_is_the_time_less_the_period);
    RUN_TEST(test_series_time_retention_cutoff_is_zero_when_retention_is_off);
    RUN_TEST(test_series_time_retention_cutoff_is_zero_when_the_period_reaches_time_zero);
    RUN_TEST(test_series_time_retention_cutoff_at_the_top_of_the_range);
    RUN_TEST(test_series_open_twice_without_an_append_reads_the_same_records);
    return UNITY_END();
}
