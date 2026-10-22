#include <stdio.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/trace.h>

#include "unity.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static void expect_stream_text(FILE *stream, const char *expected)
{
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));

    char actual[512] = {0};
    const size_t read_count = fread(actual, 1U, sizeof(actual) - 1U, stream);
    TEST_ASSERT_EQUAL_UINT(strlen(expected), read_count);
    TEST_ASSERT_EQUAL_STRING(expected, actual);
}

static void test_flash_operation_record_has_exact_jsonl_encoding(void)
{
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"flash_operation\","
        "\"operation_index\":7,\"operation\":\"program\",\"address_bytes\":4,"
        "\"length_bytes\":3,\"result\":0}\n";
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_trace_write_flash_operation(stream, 7U, FSIM_TRACE_OPERATION_PROGRAM,
                                                           4U, 3U, FSIM_STATUS_OK));
    expect_stream_text(stream, expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_read_and_erase_records_keep_their_operation_names_and_results(void)
{
    static const char expected[] =
        "{\"schema_version\":1,\"record_type\":\"flash_operation\","
        "\"operation_index\":1,\"operation\":\"read\",\"address_bytes\":0,"
        "\"length_bytes\":2,\"result\":0}\n"
        "{\"schema_version\":1,\"record_type\":\"flash_operation\","
        "\"operation_index\":2,\"operation\":\"erase\",\"address_bytes\":4,"
        "\"length_bytes\":4,\"result\":-3}\n";
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_trace_write_flash_operation(stream, 1U, FSIM_TRACE_OPERATION_READ,
                                                           0U, 2U, FSIM_STATUS_OK));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_trace_write_flash_operation(stream, 2U, FSIM_TRACE_OPERATION_ERASE,
                                                           4U, 4U, FSIM_STATUS_OUT_OF_RANGE));
    expect_stream_text(stream, expected);
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_invalid_flash_operation_record_does_not_write(void)
{
    FILE *stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_trace_write_flash_operation(stream, 0U, FSIM_TRACE_OPERATION_READ,
                                                           0U, 1U, FSIM_STATUS_OK));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_INVALID_ARGUMENT,
        fsim_trace_write_flash_operation(stream, 1U, FSIM_TRACE_OPERATION_ERASE, 0U, 1U, 1));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_trace_write_flash_operation(stream, 1U, FSIM_TRACE_OPERATION_INVALID,
                                                           0U, 1U, FSIM_STATUS_OK));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_trace_write_flash_operation(NULL, 1U, FSIM_TRACE_OPERATION_READ, 0U,
                                                           1U, FSIM_STATUS_OK));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_EQUAL_INT(EOF, fgetc(stream));
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

static void test_write_to_read_only_stream_reports_io_error(void)
{
    FILE *stream = fopen("/dev/null", "rb");
    TEST_ASSERT_NOT_NULL(stream);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_IO_ERROR,
                          fsim_trace_write_flash_operation(stream, 1U, FSIM_TRACE_OPERATION_READ,
                                                           0U, 1U, FSIM_STATUS_OK));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

struct observed_operation {
    uint64_t operation_index;
    enum fsim_trace_operation operation;
    uint64_t address_bytes;
    uint64_t length_bytes;
};

static struct observed_operation observed_operations[8];
static size_t observed_operation_count;
static void *observed_context;

static void record_observed_operation(void *context, uint64_t operation_index,
                                      enum fsim_trace_operation operation, uint64_t address_bytes,
                                      uint64_t length_bytes)
{
    observed_context = context;
    if (observed_operation_count < sizeof(observed_operations) / sizeof(observed_operations[0])) {
        observed_operations[observed_operation_count] = (struct observed_operation){
            .operation_index = operation_index,
            .operation = operation,
            .address_bytes = address_bytes,
            .length_bytes = length_bytes,
        };
    }
    ++observed_operation_count;
}

static void test_operation_observer_reports_each_completed_operation_in_order(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 16U,
                                           .sector_count = 2U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    const uint8_t program_bytes[4] = {0xAAU, 0xAAU, 0xAAU, 0xAAU};
    uint8_t buffer[4] = {0U, 0U, 0U, 0U};
    struct fsim_device *device = NULL;
    int marker = 0;
    observed_operation_count = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              device, record_observed_operation, &marker));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, buffer, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, program_bytes, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, fsim_read(device, 40U, buffer, 4U));

    TEST_ASSERT_EQUAL_UINT(3U, observed_operation_count);
    TEST_ASSERT_TRUE(observed_context == &marker);
    TEST_ASSERT_EQUAL_UINT64(1U, observed_operations[0].operation_index);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_READ, observed_operations[0].operation);
    TEST_ASSERT_EQUAL_UINT64(0U, observed_operations[0].address_bytes);
    TEST_ASSERT_EQUAL_UINT64(4U, observed_operations[0].length_bytes);
    TEST_ASSERT_EQUAL_UINT64(2U, observed_operations[1].operation_index);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_PROGRAM, observed_operations[1].operation);
    TEST_ASSERT_EQUAL_UINT64(0U, observed_operations[1].address_bytes);
    TEST_ASSERT_EQUAL_UINT64(4U, observed_operations[1].length_bytes);
    TEST_ASSERT_EQUAL_UINT64(3U, observed_operations[2].operation_index);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_ERASE, observed_operations[2].operation);
    TEST_ASSERT_EQUAL_UINT64(16U, observed_operations[2].address_bytes);
    TEST_ASSERT_EQUAL_UINT64(16U, observed_operations[2].length_bytes);
    fsim_device_destroy(device);
}

/* Interrupts one program with a clean cut whose phase is the driver's single choice, then reopens
 * the device. */
static void cut_program(struct fsim_device *device, uint32_t phase, const uint8_t *bytes)
{
    struct choice_driver *choices = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(&phase, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(device, 1U, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 0U, bytes, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    choice_driver_destroy(choices);
}

/* A clean cut before an operation leaves it unreported, because it never runs. A clean cut after
 * an operation, a torn program and a torn erase count the operation, and the observer reports it.
 * The torn program chooses 0 completed units, then one state for each of the four bits that 0xAA
 * clears in byte 4; the torn erase chooses one state for each bit of sector 1. */
static void test_operation_observer_reports_interrupted_operations_that_ran(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 16U,
                                           .sector_count = 2U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    const uint8_t program_bytes[4] = {0xAAU, 0xAAU, 0xAAU, 0xAAU};
    const uint32_t torn_program_states[5] = {0U, 1U, 1U, 1U, 1U};
    static const uint32_t torn_erase_states[128] = {0U};
    struct choice_driver *program_choices = NULL;
    struct choice_driver *erase_choices = NULL;
    struct fsim_device *device = NULL;
    observed_operation_count = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              device, record_observed_operation, NULL));
    cut_program(device, 0U, program_bytes);
    TEST_ASSERT_EQUAL_UINT(0U, observed_operation_count);
    cut_program(device, 1U, program_bytes);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(torn_program_states, 5U, &program_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_program(device, 2U, program_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 4U, program_bytes, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(torn_erase_states, 128U, &erase_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(device, 3U, 1U, erase_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, 1U));
    choice_driver_destroy(erase_choices);
    choice_driver_destroy(program_choices);
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_UINT(3U, observed_operation_count);
    TEST_ASSERT_EQUAL_UINT64(1U, observed_operations[0].operation_index);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_PROGRAM, observed_operations[0].operation);
    TEST_ASSERT_EQUAL_UINT64(0U, observed_operations[0].address_bytes);
    TEST_ASSERT_EQUAL_UINT64(4U, observed_operations[0].length_bytes);
    TEST_ASSERT_EQUAL_UINT64(2U, observed_operations[1].operation_index);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_PROGRAM, observed_operations[1].operation);
    TEST_ASSERT_EQUAL_UINT64(4U, observed_operations[1].address_bytes);
    TEST_ASSERT_EQUAL_UINT64(4U, observed_operations[1].length_bytes);
    TEST_ASSERT_EQUAL_UINT64(3U, observed_operations[2].operation_index);
    TEST_ASSERT_EQUAL_INT(FSIM_TRACE_OPERATION_ERASE, observed_operations[2].operation);
    TEST_ASSERT_EQUAL_UINT64(16U, observed_operations[2].address_bytes);
    TEST_ASSERT_EQUAL_UINT64(16U, observed_operations[2].length_bytes);
}

static void test_operation_observer_rejects_null_device(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_set_operation_observer(
                                                            NULL, record_observed_operation, NULL));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_flash_operation_record_has_exact_jsonl_encoding);
    RUN_TEST(test_read_and_erase_records_keep_their_operation_names_and_results);
    RUN_TEST(test_invalid_flash_operation_record_does_not_write);
    RUN_TEST(test_write_to_read_only_stream_reports_io_error);
    RUN_TEST(test_operation_observer_reports_each_completed_operation_in_order);
    RUN_TEST(test_operation_observer_reports_interrupted_operations_that_ran);
    RUN_TEST(test_operation_observer_rejects_null_device);
    return UNITY_END();
}
