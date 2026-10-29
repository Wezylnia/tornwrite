/* The comparison_endurance record as JSON Lines. Each record is written from literal fields and
 * compared as a whole line with the line that docs/record-schema.md defines.
 * NO_MEMORY and COUNTER_OVERFLOW of the writer are not reached: they need a failed host allocation
 * or a record text longer than SIZE_MAX bytes. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <comparison/endurance.h>

#include "unity.h"

#define LINE_CAPACITY 2048U
#define SECTORS       2U

static FILE *stream;
static struct comparison_config config;
static struct wl_mix mix;
static struct comparison_endurance endurance;
static uint64_t counts[COMPARISON_ENDURANCE_EVENT_COUNT * SECTORS];

void setUp(void)
{
    memset(&config, 0, sizeof(config));
    config.geometry = (struct fsim_geometry){.sector_size_bytes = 4096U,
                                             .sector_count = SECTORS,
                                             .read_unit_bytes = 1U,
                                             .program_unit_bytes = 1U};
    config.workload_seed = 1234U;
    config.key_count = 24U;
    config.operation_count = 50000U;
    memset(&mix, 0, sizeof(mix));
    mix.weights[WL_OPERATION_GET] = 1U;
    mix.weights[WL_OPERATION_PUT] = 8U;
    mix.weights[WL_OPERATION_DELETE] = 2U;
    memset(&endurance, 0, sizeof(endurance));
    memset(counts, 0, sizeof(counts));
    endurance.sector_count = SECTORS;
    endurance.endurance_erases = 100U;
    endurance.operation_cap = 50000U;
    endurance.operations_run = 812U;
    endurance.stop_reason = COMPARISON_ENDURANCE_STOP_UNUSABLE;
    endurance.failed_flash_operation_count = 9U;
    endurance.refused_put_count = 3U;
    endurance.event_erase_counts = counts;
    stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
}

void tearDown(void)
{
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    stream = NULL;
}

/* Compares the only line of the stream with `expected`, which ends with LF. */
static void expect_line(const char *expected)
{
    char line[LINE_CAPACITY] = {0};

    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_NOT_NULL(fgets(line, sizeof(line), stream));
    TEST_ASSERT_EQUAL_STRING(expected, line);
}

static void set_event(enum comparison_endurance_event_kind kind, uint64_t operation_index,
                      uint64_t payload_bytes, uint64_t first_count, uint64_t second_count)
{
    endurance.events[kind].reached = true;
    endurance.events[kind].operation_index = operation_index;
    endurance.events[kind].payload_bytes = payload_bytes;
    counts[(size_t)kind * SECTORS] = first_count;
    counts[((size_t)kind * SECTORS) + 1U] = second_count;
}

static enum comparison_status write_record(const char *library)
{
    return comparison_write_endurance_record(stream, library, &config, &mix, &endurance);
}

/* A measure with three of its four events: the fields come in the order of docs/record-schema.md,
 * and the event that did not happen is null. */
void test_the_record_has_every_field_in_order_and_null_for_an_event_that_did_not_happen(void)
{
    set_event(COMPARISON_ENDURANCE_EVENT_FAILED_FLASH_OPERATION, 700U, 14000U, 99U, 100U);
    set_event(COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR, 705U, 14080U, 99U, 101U);
    set_event(COMPARISON_ENDURANCE_EVENT_STOP, 811U, 14080U, 100U, 103U);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, write_record("flashkv"));
    expect_line(
        "{\"schema_version\":1,\"record_type\":\"comparison_endurance\",\"library\":\"flashkv\","
        "\"workload_seed\":1234,\"key_count\":24,"
        "\"weights\":{\"get\":1,\"put\":8,\"delete\":2},\"sector_count\":2,"
        "\"endurance_erases\":100,\"operation_cap\":50000,\"operations_run\":812,"
        "\"stop_reason\":\"unusable\",\"failed_flash_operation_count\":9,"
        "\"refused_put_count\":3,"
        "\"first_failed_flash_operation\":{\"operation_index\":700,\"payload_bytes\":14000,"
        "\"sector_erase_counts\":[99,100]},"
        "\"first_user_visible_error\":{\"operation_index\":705,\"payload_bytes\":14080,"
        "\"sector_erase_counts\":[99,101]},"
        "\"first_lost_acknowledgement\":null,"
        "\"stop\":{\"operation_index\":811,\"payload_bytes\":14080,"
        "\"sector_erase_counts\":[100,103]}}\n");
}

/* A measure that reached the cap has the stop event alone, and the other three are null. */
void test_a_measure_that_reached_the_cap_has_only_the_stop_event(void)
{
    endurance.stop_reason = COMPARISON_ENDURANCE_STOP_OPERATION_CAP;
    endurance.operations_run = 50000U;
    endurance.failed_flash_operation_count = 0U;
    endurance.refused_put_count = 0U;
    set_event(COMPARISON_ENDURANCE_EVENT_STOP, 49999U, 1000000U, 7U, 8U);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, write_record("flashkv"));
    expect_line(
        "{\"schema_version\":1,\"record_type\":\"comparison_endurance\",\"library\":\"flashkv\","
        "\"workload_seed\":1234,\"key_count\":24,"
        "\"weights\":{\"get\":1,\"put\":8,\"delete\":2},\"sector_count\":2,"
        "\"endurance_erases\":100,\"operation_cap\":50000,\"operations_run\":50000,"
        "\"stop_reason\":\"operation_cap\",\"failed_flash_operation_count\":0,"
        "\"refused_put_count\":0,"
        "\"first_failed_flash_operation\":null,\"first_user_visible_error\":null,"
        "\"first_lost_acknowledgement\":null,"
        "\"stop\":{\"operation_index\":49999,\"payload_bytes\":1000000,"
        "\"sector_erase_counts\":[7,8]}}\n");
}

/* The lost acknowledgement is the third event, and a restart that does not mount names its own stop
 * reason. */
void test_a_lost_acknowledgement_and_a_mount_failure_are_written(void)
{
    endurance.stop_reason = COMPARISON_ENDURANCE_STOP_MOUNT_FAILED;
    set_event(COMPARISON_ENDURANCE_EVENT_LOST_ACKNOWLEDGEMENT, 99U, 2000U, 1U, 2U);
    set_event(COMPARISON_ENDURANCE_EVENT_STOP, 199U, 4000U, 3U, 4U);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, write_record("spiffs"));
    expect_line(
        "{\"schema_version\":1,\"record_type\":\"comparison_endurance\",\"library\":\"spiffs\","
        "\"workload_seed\":1234,\"key_count\":24,"
        "\"weights\":{\"get\":1,\"put\":8,\"delete\":2},\"sector_count\":2,"
        "\"endurance_erases\":100,\"operation_cap\":50000,\"operations_run\":812,"
        "\"stop_reason\":\"mount_failed\",\"failed_flash_operation_count\":9,"
        "\"refused_put_count\":3,"
        "\"first_failed_flash_operation\":null,\"first_user_visible_error\":null,"
        "\"first_lost_acknowledgement\":{\"operation_index\":99,\"payload_bytes\":2000,"
        "\"sector_erase_counts\":[1,2]},"
        "\"stop\":{\"operation_index\":199,\"payload_bytes\":4000,"
        "\"sector_erase_counts\":[3,4]}}\n");
}

/* A field at the largest value of its width is written in full. */
void test_the_largest_values_are_written_in_full(void)
{
    mix.weights[WL_OPERATION_GET] = UINT32_MAX;
    endurance.stop_reason = COMPARISON_ENDURANCE_STOP_OPERATION_CAP;
    endurance.operation_cap = UINT64_MAX;
    set_event(COMPARISON_ENDURANCE_EVENT_STOP, UINT64_MAX, UINT64_MAX, UINT64_MAX, 0U);
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, write_record("flashkv"));
    expect_line(
        "{\"schema_version\":1,\"record_type\":\"comparison_endurance\",\"library\":\"flashkv\","
        "\"workload_seed\":1234,\"key_count\":24,"
        "\"weights\":{\"get\":4294967295,\"put\":8,\"delete\":2},\"sector_count\":2,"
        "\"endurance_erases\":100,\"operation_cap\":18446744073709551615,"
        "\"operations_run\":812,"
        "\"stop_reason\":\"operation_cap\",\"failed_flash_operation_count\":9,"
        "\"refused_put_count\":3,"
        "\"first_failed_flash_operation\":null,\"first_user_visible_error\":null,"
        "\"first_lost_acknowledgement\":null,"
        "\"stop\":{\"operation_index\":18446744073709551615,"
        "\"payload_bytes\":18446744073709551615,"
        "\"sector_erase_counts\":[18446744073709551615,0]}}\n");
}

/* With one sector each row of erase counts has one entry, and the row of the stop event is the
 * fourth. */
void test_a_flash_of_one_sector_gives_arrays_of_one_count(void)
{
    uint64_t one_sector_counts[COMPARISON_ENDURANCE_EVENT_COUNT] = {11U, 12U, 13U, 14U};

    config.geometry.sector_count = 1U;
    endurance.sector_count = 1U;
    endurance.event_erase_counts = one_sector_counts;
    endurance.stop_reason = COMPARISON_ENDURANCE_STOP_OPERATION_CAP;
    endurance.events[COMPARISON_ENDURANCE_EVENT_FAILED_FLASH_OPERATION].reached = true;
    endurance.events[COMPARISON_ENDURANCE_EVENT_STOP].reached = true;
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_OK, write_record("flashkv"));
    expect_line(
        "{\"schema_version\":1,\"record_type\":\"comparison_endurance\",\"library\":\"flashkv\","
        "\"workload_seed\":1234,\"key_count\":24,"
        "\"weights\":{\"get\":1,\"put\":8,\"delete\":2},\"sector_count\":1,"
        "\"endurance_erases\":100,\"operation_cap\":50000,\"operations_run\":812,"
        "\"stop_reason\":\"operation_cap\",\"failed_flash_operation_count\":9,"
        "\"refused_put_count\":3,"
        "\"first_failed_flash_operation\":{\"operation_index\":0,\"payload_bytes\":0,"
        "\"sector_erase_counts\":[11]},"
        "\"first_user_visible_error\":null,\"first_lost_acknowledgement\":null,"
        "\"stop\":{\"operation_index\":0,\"payload_bytes\":0,\"sector_erase_counts\":[14]}}\n");
}

/* Every refusal writes no byte: NULL arguments, a measure without erase counts, a sector count that
 * differs from the configuration's, a stop reason that is none of the three, and a measure whose
 * stop event did not happen. */
void test_invalid_arguments_write_nothing_and_return_invalid_argument(void)
{
    struct comparison_endurance invalid;
    char probe[1] = {0};

    set_event(COMPARISON_ENDURANCE_EVENT_STOP, 811U, 14080U, 100U, 103U);
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_write_endurance_record(NULL, "flashkv", &config, &mix, &endurance));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_endurance_record(stream, NULL, &config, &mix, &endurance));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_endurance_record(stream, "flashkv", NULL, &mix, &endurance));
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_write_endurance_record(stream, "flashkv", &config, NULL, &endurance));
    TEST_ASSERT_EQUAL(COMPARISON_STATUS_INVALID_ARGUMENT,
                      comparison_write_endurance_record(stream, "flashkv", &config, &mix, NULL));
    invalid = endurance;
    invalid.event_erase_counts = NULL;
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_write_endurance_record(stream, "flashkv", &config, &mix, &invalid));
    invalid = endurance;
    invalid.sector_count = SECTORS + 1U;
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_write_endurance_record(stream, "flashkv", &config, &mix, &invalid));
    invalid = endurance;
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
    invalid.stop_reason = (enum comparison_endurance_stop)3;
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_write_endurance_record(stream, "flashkv", &config, &mix, &invalid));
    invalid = endurance;
    invalid.events[COMPARISON_ENDURANCE_EVENT_STOP].reached = false;
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_INVALID_ARGUMENT,
        comparison_write_endurance_record(stream, "flashkv", &config, &mix, &invalid));
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    TEST_ASSERT_EQUAL_UINT32(0U, (uint32_t)fread(probe, 1U, sizeof(probe), stream));
}

/* The stop reasons have the names of the record; a value that is none of the three has none. */
void test_the_stop_reasons_have_the_names_of_the_record(void)
{
    TEST_ASSERT_EQUAL_STRING(
        "operation_cap", comparison_endurance_stop_name(COMPARISON_ENDURANCE_STOP_OPERATION_CAP));
    TEST_ASSERT_EQUAL_STRING(
        "mount_failed", comparison_endurance_stop_name(COMPARISON_ENDURANCE_STOP_MOUNT_FAILED));
    TEST_ASSERT_EQUAL_STRING("unusable",
                             comparison_endurance_stop_name(COMPARISON_ENDURANCE_STOP_UNUSABLE));
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
    TEST_ASSERT_NULL(comparison_endurance_stop_name((enum comparison_endurance_stop)3));
    /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
    TEST_ASSERT_NULL(comparison_endurance_stop_name((enum comparison_endurance_stop) - 1));
}

/* A stream that rejects the bytes gives IO_ERROR. */
void test_a_stream_that_rejects_the_bytes_is_an_io_error(void)
{
    FILE *read_only = fopen("/dev/null", "rb");

    TEST_ASSERT_NOT_NULL(read_only);
    set_event(COMPARISON_ENDURANCE_EVENT_STOP, 811U, 14080U, 100U, 103U);
    TEST_ASSERT_EQUAL(
        COMPARISON_STATUS_IO_ERROR,
        comparison_write_endurance_record(read_only, "flashkv", &config, &mix, &endurance));
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(read_only));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_record_has_every_field_in_order_and_null_for_an_event_that_did_not_happen);
    RUN_TEST(test_a_measure_that_reached_the_cap_has_only_the_stop_event);
    RUN_TEST(test_a_lost_acknowledgement_and_a_mount_failure_are_written);
    RUN_TEST(test_the_largest_values_are_written_in_full);
    RUN_TEST(test_a_flash_of_one_sector_gives_arrays_of_one_count);
    RUN_TEST(test_invalid_arguments_write_nothing_and_return_invalid_argument);
    RUN_TEST(test_the_stop_reasons_have_the_names_of_the_record);
    RUN_TEST(test_a_stream_that_rejects_the_bytes_is_an_io_error);
    return UNITY_END();
}
