#include <stdio.h>
#include <string.h>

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
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_flash_operation_record_has_exact_jsonl_encoding);
    RUN_TEST(test_read_and_erase_records_keep_their_operation_names_and_results);
    RUN_TEST(test_invalid_flash_operation_record_does_not_write);
    RUN_TEST(test_write_to_read_only_stream_reports_io_error);
    return UNITY_END();
}
