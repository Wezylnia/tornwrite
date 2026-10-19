#include <stdbool.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "unity.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_new_device_reads_as_erased(void)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = 4U,
        .sector_count = 2U,
        .read_unit_bytes = 1U,
        .program_unit_bytes = 1U,
    };
    const uint8_t expected[8] = {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
    uint8_t actual[sizeof(expected)] = {0U};
    struct fsim_device *device = NULL;

    const enum fsim_status create_status =
        fsim_device_create(&geometry, &fsim_profile_generic_nor, &device);
    const int device_was_created = device != NULL;
    enum fsim_status read_status = FSIM_STATUS_INVALID_ARGUMENT;
    if (create_status == FSIM_STATUS_OK && device != NULL) {
        read_status = fsim_read(device, 0U, actual, sizeof(actual));
    }

    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
    TEST_ASSERT_TRUE(device_was_created);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, actual, sizeof(expected));
}

static void test_nor_programming_applies_bitwise_and(void)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = 4U,
        .sector_count = 1U,
        .read_unit_bytes = 1U,
        .program_unit_bytes = 1U,
    };
    const uint8_t first_program[4] = {0xF0U, 0x0FU, 0xAAU, 0x55U};
    const uint8_t second_program[4] = {0xCCU, 0xF3U, 0x55U, 0xAAU};
    const uint8_t expected[4] = {0xC0U, 0x03U, 0x00U, 0x00U};
    uint8_t actual[sizeof(expected)] = {0U};
    struct fsim_device *device = NULL;

    const enum fsim_status create_status =
        fsim_device_create(&geometry, &fsim_profile_generic_nor, &device);
    if (create_status != FSIM_STATUS_OK) {
        fsim_device_destroy(device);
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
        return;
    }

    const enum fsim_status first_status =
        fsim_program(device, 0U, first_program, sizeof(first_program));
    const enum fsim_status second_status =
        fsim_program(device, 0U, second_program, sizeof(second_program));
    const enum fsim_status read_status = fsim_read(device, 0U, actual, sizeof(actual));
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, first_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, second_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, actual, sizeof(expected));
}

static void test_erasing_a_sector_restores_bytes_and_increments_its_count(void)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = 4U,
        .sector_count = 2U,
        .read_unit_bytes = 1U,
        .program_unit_bytes = 1U,
    };
    const uint8_t sector_zero_data[4] = {0x00U, 0x12U, 0x34U, 0x56U};
    const uint8_t sector_one_data[4] = {0x87U, 0x65U, 0x43U, 0x21U};
    const uint8_t expected[8] = {0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x87U, 0x65U, 0x43U, 0x21U};
    uint8_t actual[sizeof(expected)] = {0U};
    uint64_t sector_zero_erase_count = UINT64_MAX;
    uint64_t sector_one_erase_count = UINT64_MAX;
    struct fsim_device *device = NULL;

    const enum fsim_status create_status =
        fsim_device_create(&geometry, &fsim_profile_generic_nor, &device);
    if (create_status != FSIM_STATUS_OK) {
        fsim_device_destroy(device);
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
        return;
    }

    const enum fsim_status program_zero_status =
        fsim_program(device, 0U, sector_zero_data, sizeof(sector_zero_data));
    const enum fsim_status program_one_status =
        fsim_program(device, 4U, sector_one_data, sizeof(sector_one_data));
    const enum fsim_status erase_status = fsim_erase_sector(device, 0U);
    const enum fsim_status read_status = fsim_read(device, 0U, actual, sizeof(actual));
    const enum fsim_status count_zero_status =
        fsim_get_erase_count(device, 0U, &sector_zero_erase_count);
    const enum fsim_status count_one_status =
        fsim_get_erase_count(device, 1U, &sector_one_erase_count);
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_zero_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_one_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, erase_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, count_zero_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, count_one_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, actual, sizeof(expected));
    TEST_ASSERT_EQUAL_UINT64(1U, sector_zero_erase_count);
    TEST_ASSERT_EQUAL_UINT64(0U, sector_one_erase_count);
}

static void test_invalid_accesses_preserve_device_and_output_state(void)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = 4U,
        .sector_count = 1U,
        .read_unit_bytes = 2U,
        .program_unit_bytes = 2U,
    };
    const uint8_t initial_data[2] = {0x12U, 0x34U};
    const uint8_t rejected_program_data[2] = {0x00U, 0x00U};
    const uint8_t expected_invalid_read_buffer[2] = {0xA5U, 0xA5U};
    const uint8_t expected_data[4] = {0x12U, 0x34U, 0xFFU, 0xFFU};
    uint8_t invalid_read_buffer[2] = {0xA5U, 0xA5U};
    uint8_t actual_data[sizeof(expected_data)] = {0U};
    struct fsim_device *device = NULL;

    const enum fsim_status create_status =
        fsim_device_create(&geometry, &fsim_profile_generic_nor, &device);
    if (create_status != FSIM_STATUS_OK) {
        fsim_device_destroy(device);
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
        return;
    }

    const enum fsim_status initial_program_status =
        fsim_program(device, 0U, initial_data, sizeof(initial_data));
    const enum fsim_status unaligned_read_status = fsim_read(device, 0U, invalid_read_buffer, 1U);
    const enum fsim_status out_of_range_read_status =
        fsim_read(device, 3U, invalid_read_buffer, sizeof(invalid_read_buffer));
    const enum fsim_status unaligned_program_status =
        fsim_program(device, 1U, rejected_program_data, sizeof(rejected_program_data));
    const enum fsim_status null_buffer_read_status = fsim_read(device, 0U, NULL, 2U);
    const enum fsim_status null_buffer_program_status = fsim_program(device, 0U, NULL, 2U);
    const enum fsim_status overflowing_program_status =
        fsim_program(device, SIZE_MAX, rejected_program_data, sizeof(rejected_program_data));
    const enum fsim_status read_status = fsim_read(device, 0U, actual_data, sizeof(actual_data));
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, initial_program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_ALIGNMENT, unaligned_read_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, out_of_range_read_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_ALIGNMENT, unaligned_program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, null_buffer_read_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, null_buffer_program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, overflowing_program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_invalid_read_buffer, invalid_read_buffer,
                                  sizeof(expected_invalid_read_buffer));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_data, actual_data, sizeof(expected_data));
}

static void test_invalid_erase_preserves_sector_contents_and_count(void)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = 4U,
        .sector_count = 1U,
        .read_unit_bytes = 1U,
        .program_unit_bytes = 1U,
    };
    const uint8_t initial_data[4] = {0x10U, 0x20U, 0x30U, 0x40U};
    uint8_t actual_data[sizeof(initial_data)] = {0U};
    uint64_t erase_count = UINT64_MAX;
    struct fsim_device *device = NULL;

    const enum fsim_status create_status =
        fsim_device_create(&geometry, &fsim_profile_generic_nor, &device);
    if (create_status != FSIM_STATUS_OK) {
        fsim_device_destroy(device);
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
        return;
    }

    const enum fsim_status program_status =
        fsim_program(device, 0U, initial_data, sizeof(initial_data));
    const enum fsim_status erase_status = fsim_erase_sector(device, 1U);
    const enum fsim_status read_status = fsim_read(device, 0U, actual_data, sizeof(actual_data));
    const enum fsim_status count_status = fsim_get_erase_count(device, 0U, &erase_count);
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, erase_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, count_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(initial_data, actual_data, sizeof(initial_data));
    TEST_ASSERT_EQUAL_UINT64(0U, erase_count);
}

static void test_zero_length_operations_at_device_end_are_no_ops(void)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = 4U,
        .sector_count = 1U,
        .read_unit_bytes = 2U,
        .program_unit_bytes = 2U,
    };
    const uint8_t expected[4] = {0xFFU, 0xFFU, 0xFFU, 0xFFU};
    uint8_t actual[sizeof(expected)] = {0U};
    struct fsim_device *device = NULL;

    const enum fsim_status create_status =
        fsim_device_create(&geometry, &fsim_profile_generic_nor, &device);
    if (create_status != FSIM_STATUS_OK) {
        fsim_device_destroy(device);
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
        return;
    }

    const enum fsim_status read_status = fsim_read(device, 4U, NULL, 0U);
    const enum fsim_status program_status = fsim_program(device, 4U, NULL, 0U);
    const enum fsim_status contents_status = fsim_read(device, 0U, actual, sizeof(actual));
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, contents_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, actual, sizeof(expected));
}

static void test_geometry_size_overflow_is_rejected(void)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = SIZE_MAX,
        .sector_count = 2U,
        .read_unit_bytes = 1U,
        .program_unit_bytes = 1U,
    };
    struct fsim_device *device = NULL;

    const enum fsim_status create_status =
        fsim_device_create(&geometry, &fsim_profile_generic_nor, &device);
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_GEOMETRY, create_status);
    TEST_ASSERT_NULL(device);
}

static void test_timing_counts_only_successful_nonempty_operations(void)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = 4U,
        .sector_count = 1U,
        .read_unit_bytes = 1U,
        .program_unit_bytes = 1U,
    };
    const struct fsim_timing timing = {
        .read_ns_per_byte = 2U,
        .program_ns_per_byte = 3U,
        .erase_ns_per_sector = 100U,
    };
    const uint8_t program_data[2] = {0x12U, 0x34U};
    uint8_t read_data[2] = {0U};
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = NULL;

    const enum fsim_status create_status =
        fsim_device_create(&geometry, &fsim_profile_generic_nor, &device);
    if (create_status != FSIM_STATUS_OK) {
        fsim_device_destroy(device);
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
        return;
    }

    const enum fsim_status timing_status = fsim_device_set_timing(device, &timing);
    const enum fsim_status read_status = fsim_read(device, 0U, read_data, sizeof(read_data));
    const enum fsim_status program_status =
        fsim_program(device, 0U, program_data, sizeof(program_data));
    const enum fsim_status erase_status = fsim_erase_sector(device, 0U);
    const enum fsim_status invalid_erase_status = fsim_erase_sector(device, 1U);
    const enum fsim_status empty_read_status = fsim_read(device, 4U, NULL, 0U);
    const enum fsim_status empty_program_status = fsim_program(device, 4U, NULL, 0U);
    const enum fsim_status stats_status = fsim_device_get_stats(device, &stats);
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, timing_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, erase_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, invalid_erase_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, empty_read_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, empty_program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, stats_status);
    TEST_ASSERT_EQUAL_UINT64(3U, stats.operation_count);
    TEST_ASSERT_EQUAL_UINT64(110U, stats.simulated_time_ns);
}

static void test_read_time_multiplication_overflow_preserves_output(void)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = 4U,
        .sector_count = 1U,
        .read_unit_bytes = 1U,
        .program_unit_bytes = 1U,
    };
    const struct fsim_timing maximum_timing = {
        .read_ns_per_byte = UINT64_MAX,
        .program_ns_per_byte = UINT64_MAX,
        .erase_ns_per_sector = UINT64_MAX,
    };
    const uint8_t expected_overflowing_read[2] = {0xA5U, 0xA5U};
    uint8_t overflowing_read[2] = {0xA5U, 0xA5U};
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = NULL;

    const enum fsim_status create_status =
        fsim_device_create(&geometry, &fsim_profile_generic_nor, &device);
    if (create_status != FSIM_STATUS_OK) {
        fsim_device_destroy(device);
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
        return;
    }

    const enum fsim_status timing_status = fsim_device_set_timing(device, &maximum_timing);
    const enum fsim_status read_status =
        fsim_read(device, 0U, overflowing_read, sizeof(overflowing_read));
    const enum fsim_status stats_status = fsim_device_get_stats(device, &stats);
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, timing_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_COUNTER_OVERFLOW, read_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, stats_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_overflowing_read, overflowing_read,
                                  sizeof(expected_overflowing_read));
    TEST_ASSERT_EQUAL_UINT64(0U, stats.operation_count);
    TEST_ASSERT_EQUAL_UINT64(0U, stats.simulated_time_ns);
}

static void test_accumulated_time_overflow_rejects_program_and_erase(void)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = 4U,
        .sector_count = 1U,
        .read_unit_bytes = 1U,
        .program_unit_bytes = 1U,
    };
    const struct fsim_timing maximum_timing = {
        .read_ns_per_byte = UINT64_MAX,
        .program_ns_per_byte = UINT64_MAX,
        .erase_ns_per_sector = UINT64_MAX,
    };
    const struct fsim_timing zero_timing = {0U, 0U, 0U};
    const uint8_t expected[4] = {0xFFU, 0xFFU, 0xFFU, 0xFFU};
    const uint8_t program_byte = 0x00U;
    uint8_t first_read = 0U;
    uint8_t actual[sizeof(expected)] = {0U};
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = NULL;

    const enum fsim_status create_status =
        fsim_device_create(&geometry, &fsim_profile_generic_nor, &device);
    if (create_status != FSIM_STATUS_OK) {
        fsim_device_destroy(device);
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
        return;
    }

    const enum fsim_status timing_status = fsim_device_set_timing(device, &maximum_timing);
    const enum fsim_status first_read_status = fsim_read(device, 0U, &first_read, 1U);
    const enum fsim_status program_status = fsim_program(device, 0U, &program_byte, 1U);
    const enum fsim_status erase_status = fsim_erase_sector(device, 0U);
    const enum fsim_status stats_status = fsim_device_get_stats(device, &stats);
    const enum fsim_status zero_timing_status = fsim_device_set_timing(device, &zero_timing);
    const enum fsim_status final_read_status = fsim_read(device, 0U, actual, sizeof(actual));
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, timing_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, first_read_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_COUNTER_OVERFLOW, program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_COUNTER_OVERFLOW, erase_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, stats_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, zero_timing_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, final_read_status);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, first_read);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, actual, sizeof(expected));
    TEST_ASSERT_EQUAL_UINT64(1U, stats.operation_count);
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, stats.simulated_time_ns);
}

static void test_device_queries_return_geometry_and_interruption_state(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4U,
                                           .sector_count = 2U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    const uint8_t data = 0x00U;
    const uint32_t cut_phase = 0U;
    struct choice_driver *choices = NULL;
    struct fsim_device *device = NULL;
    struct fsim_geometry actual_geometry = {0U, 0U, 0U, 0U};
    bool interrupted = true;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_geometry(device, &actual_geometry));
    TEST_ASSERT_EQUAL_UINT32(4U, actual_geometry.sector_size_bytes);
    TEST_ASSERT_EQUAL_UINT32(2U, actual_geometry.sector_count);
    TEST_ASSERT_EQUAL_UINT32(1U, actual_geometry.read_unit_bytes);
    TEST_ASSERT_EQUAL_UINT32(1U, actual_geometry.program_unit_bytes);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(device, &interrupted));
    TEST_ASSERT_FALSE(interrupted);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(&cut_phase, 1U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(device, 1U, choices));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 0U, &data, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(device, &interrupted));
    TEST_ASSERT_TRUE(interrupted);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(device, &interrupted));
    TEST_ASSERT_FALSE(interrupted);
    fsim_device_destroy(device);
}

static void test_query_apis_reject_null_arguments(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = 4U,
                                           .sector_count = 1U,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    const struct fsim_timing timing = {1U, 1U, 1U};
    struct fsim_device *device = NULL;
    struct fsim_geometry geometry_out = {0U, 0U, 0U, 0U};
    struct fsim_stats stats_out = {0U, 0U};
    bool interrupted = false;
    uint64_t erase_count = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_get_geometry(NULL, &geometry_out));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_get_geometry(device, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_is_interrupted(NULL, &interrupted));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_is_interrupted(device, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_get_erase_count(NULL, 0U, &erase_count));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_get_erase_count(device, 0U, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_set_timing(NULL, &timing));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_set_timing(device, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_get_stats(NULL, &stats_out));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_get_stats(device, NULL));
    fsim_device_destroy(device);
}

static void test_operation_apis_reject_null_device_handles(void)
{
    uint8_t byte = 0U;
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_read(NULL, 0U, &byte, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_read_with_choices(NULL, 0U, &byte, 1U, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_program(NULL, 0U, &byte, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_program_with_choices(NULL, 0U, &byte, 1U, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_erase_sector(NULL, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_arm_clean_cut(NULL, 1U, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_arm_torn_program(NULL, 1U, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_arm_torn_erase(NULL, 1U, 0U, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_reopen(NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_save_image(NULL, "image.bin"));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_load_image(NULL, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_load_image("image.bin", NULL));
    TEST_ASSERT_NULL(device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_new_device_reads_as_erased);
    RUN_TEST(test_nor_programming_applies_bitwise_and);
    RUN_TEST(test_erasing_a_sector_restores_bytes_and_increments_its_count);
    RUN_TEST(test_invalid_accesses_preserve_device_and_output_state);
    RUN_TEST(test_invalid_erase_preserves_sector_contents_and_count);
    RUN_TEST(test_zero_length_operations_at_device_end_are_no_ops);
    RUN_TEST(test_geometry_size_overflow_is_rejected);
    RUN_TEST(test_timing_counts_only_successful_nonempty_operations);
    RUN_TEST(test_read_time_multiplication_overflow_preserves_output);
    RUN_TEST(test_accumulated_time_overflow_rejects_program_and_erase);
    RUN_TEST(test_device_queries_return_geometry_and_interruption_state);
    RUN_TEST(test_query_apis_reject_null_arguments);
    RUN_TEST(test_operation_apis_reject_null_device_handles);
    return UNITY_END();
}
