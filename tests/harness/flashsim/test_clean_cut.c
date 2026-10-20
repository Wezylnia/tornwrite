#include <errno.h>
#include <stdio.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "unity.h"

static const char image_path[] = "flashsim-clean-cut-test.bin";

/* Removes the image file when it exists; any other failure fails the test. */
static void remove_image_file(void)
{
    if (remove(image_path) != 0 && errno != ENOENT) {
        TEST_FAIL_MESSAGE("could not remove the test image file");
    }
}

void setUp(void)
{
}

void tearDown(void)
{
}

static enum fsim_status create_device(struct fsim_device **device_out)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = 4U,
        .sector_count = 1U,
        .read_unit_bytes = 1U,
        .program_unit_bytes = 1U,
    };
    return fsim_device_create(&geometry, &fsim_profile_generic_nor, device_out);
}

static void test_cut_before_operation_preserves_bytes_and_reopens(void)
{
    const uint32_t selected_phase = 0U;
    const uint8_t first_program[4] = {0xF0U, 0x0FU, 0xAAU, 0x55U};
    const uint8_t second_program[4] = {0x0FU, 0xF0U, 0x55U, 0xAAU};
    const uint8_t expected_before[4] = {0xF0U, 0x0FU, 0xAAU, 0x55U};
    const uint8_t expected_after[4] = {0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t expected_blocked_buffer[4] = {0xA5U, 0xA5U, 0xA5U, 0xA5U};
    uint8_t blocked_buffer[sizeof(expected_blocked_buffer)] = {0xA5U, 0xA5U, 0xA5U, 0xA5U};
    uint8_t before_reopen_data[sizeof(expected_before)] = {0U};
    uint8_t actual[sizeof(expected_after)] = {0U};
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;
    struct fsim_device *device = NULL;

    const enum choice_status choice_create_status =
        choice_create_replay(&selected_phase, 1U, &choices);
    const enum fsim_status create_status = create_device(&device);
    const enum fsim_status first_program_status =
        fsim_program(device, 0U, first_program, sizeof(first_program));
    const enum fsim_status arm_status = fsim_device_arm_clean_cut(device, 2U, choices);
    choice_driver_destroy(choices);
    const enum fsim_status cut_status =
        fsim_program(device, 0U, second_program, sizeof(second_program));
    const enum fsim_status blocked_read_status =
        fsim_read(device, 0U, blocked_buffer, sizeof(blocked_buffer));
    const enum fsim_status stats_status = fsim_device_get_stats(device, &stats);
    const enum fsim_status reopen_status = fsim_device_reopen(device);
    const enum fsim_status before_read_status =
        fsim_read(device, 0U, before_reopen_data, sizeof(before_reopen_data));
    const enum fsim_status after_program_status =
        fsim_program(device, 0U, second_program, sizeof(second_program));
    const enum fsim_status after_read_status = fsim_read(device, 0U, actual, sizeof(actual));
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, first_program_status);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, arm_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, cut_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_DEVICE_INTERRUPTED, blocked_read_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, stats_status);
    TEST_ASSERT_EQUAL_UINT64(1U, stats.operation_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, reopen_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, before_read_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, after_program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, after_read_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_blocked_buffer, blocked_buffer,
                                  sizeof(expected_blocked_buffer));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_before, before_reopen_data, sizeof(expected_before));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_after, actual, sizeof(expected_after));
}

static void test_cut_after_operation_keeps_complete_result_in_saved_image(void)
{
    const uint32_t selected_phase = 1U;
    const uint8_t program_data[1] = {0x35U};
    const uint8_t expected_data[4] = {0x35U, 0xFFU, 0xFFU, 0xFFU};
    const uint8_t expected_blocked_buffer[4] = {0xA5U, 0xA5U, 0xA5U, 0xA5U};
    uint8_t blocked_buffer[sizeof(expected_data)] = {0xA5U, 0xA5U, 0xA5U, 0xA5U};
    uint8_t loaded_data[sizeof(expected_data)] = {0U};
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;
    struct fsim_device *device = NULL;
    struct fsim_device *loaded_device = NULL;

    remove_image_file();
    enum choice_status choice_status = choice_create_replay(&selected_phase, 1U, &choices);
    enum fsim_status create_status = create_device(&device);
    if (choice_status != CHOICE_STATUS_OK || create_status != FSIM_STATUS_OK) {
        choice_driver_destroy(choices);
        fsim_device_destroy(device);
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_status);
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
        return;
    }

    const enum fsim_status arm_status = fsim_device_arm_clean_cut(device, 1U, choices);
    choice_driver_destroy(choices);
    const enum fsim_status program_status =
        fsim_program(device, 0U, program_data, sizeof(program_data));
    const enum fsim_status blocked_read_status =
        fsim_read(device, 0U, blocked_buffer, sizeof(blocked_buffer));
    const enum fsim_status stats_status = fsim_device_get_stats(device, &stats);
    const enum fsim_status save_status = fsim_device_save_image(device, image_path);
    const enum fsim_status load_status = fsim_device_load_image(image_path, &loaded_device);
    const enum fsim_status loaded_read_status =
        fsim_read(loaded_device, 0U, loaded_data, sizeof(loaded_data));
    fsim_device_destroy(loaded_device);
    fsim_device_destroy(device);
    remove_image_file();

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, arm_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_DEVICE_INTERRUPTED, blocked_read_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_blocked_buffer, blocked_buffer,
                                  sizeof(expected_blocked_buffer));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, stats_status);
    TEST_ASSERT_EQUAL_UINT64(1U, stats.operation_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, save_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, load_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, loaded_read_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_data, loaded_data, sizeof(expected_data));
}

static void test_cut_after_erase_persists_complete_sector_and_erase_count(void)
{
    const uint32_t selected_phase = 1U;
    const uint8_t programmed_data[4] = {0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t expected_erased_data[4] = {0xFFU, 0xFFU, 0xFFU, 0xFFU};
    uint8_t loaded_data[sizeof(expected_erased_data)] = {0U};
    uint64_t erase_count = UINT64_MAX;
    uint64_t loaded_erase_count = UINT64_MAX;
    struct choice_driver *choices = NULL;
    struct fsim_device *device = NULL;
    struct fsim_device *loaded_device = NULL;

    remove_image_file();
    const enum choice_status choice_create_status =
        choice_create_replay(&selected_phase, 1U, &choices);
    const enum fsim_status create_status = create_device(&device);
    const enum fsim_status program_status =
        fsim_program(device, 0U, programmed_data, sizeof(programmed_data));
    const enum fsim_status arm_status = fsim_device_arm_clean_cut(device, 2U, choices);
    choice_driver_destroy(choices);
    const enum fsim_status erase_status = fsim_erase_sector(device, 0U);
    const enum fsim_status count_status = fsim_get_erase_count(device, 0U, &erase_count);
    const enum fsim_status save_status = fsim_device_save_image(device, image_path);
    const enum fsim_status load_status = fsim_device_load_image(image_path, &loaded_device);
    const enum fsim_status read_status =
        fsim_read(loaded_device, 0U, loaded_data, sizeof(loaded_data));
    const enum fsim_status loaded_count_status =
        fsim_get_erase_count(loaded_device, 0U, &loaded_erase_count);
    fsim_device_destroy(loaded_device);
    fsim_device_destroy(device);
    remove_image_file();

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, arm_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, erase_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, count_status);
    TEST_ASSERT_EQUAL_UINT64(1U, erase_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, save_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, load_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, loaded_count_status);
    TEST_ASSERT_EQUAL_UINT64(1U, loaded_erase_count);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_erased_data, loaded_data, sizeof(expected_erased_data));
}

static void test_cut_after_read_returns_complete_data_and_interrupts_device(void)
{
    const uint32_t selected_phase = 1U;
    const uint8_t expected_data[4] = {0xFFU, 0xFFU, 0xFFU, 0xFFU};
    const uint8_t program_data = 0x00U;
    uint8_t actual_data[sizeof(expected_data)] = {0U};
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;
    struct fsim_device *device = NULL;

    const enum choice_status choice_create_status =
        choice_create_replay(&selected_phase, 1U, &choices);
    const enum fsim_status create_status = create_device(&device);
    const enum fsim_status arm_status = fsim_device_arm_clean_cut(device, 1U, choices);
    choice_driver_destroy(choices);
    const enum fsim_status read_status = fsim_read(device, 0U, actual_data, sizeof(actual_data));
    const enum fsim_status program_status = fsim_program(device, 0U, &program_data, 1U);
    const enum fsim_status stats_status = fsim_device_get_stats(device, &stats);
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, arm_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, read_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_DEVICE_INTERRUPTED, program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, stats_status);
    TEST_ASSERT_EQUAL_UINT64(1U, stats.operation_count);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_data, actual_data, sizeof(expected_data));
}

static void test_invalid_or_exhausted_cut_choice_does_not_arm_a_cut(void)
{
    const uint32_t selected_phase = 0U;
    struct choice_driver *choices = NULL;
    struct fsim_device *device = NULL;

    enum choice_status choice_status = choice_create_replay(&selected_phase, 1U, &choices);
    enum fsim_status create_status = create_device(&device);
    if (choice_status != CHOICE_STATUS_OK || create_status != FSIM_STATUS_OK) {
        choice_driver_destroy(choices);
        fsim_device_destroy(device);
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_status);
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
        return;
    }

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_arm_clean_cut(device, 0U, choices));
    const uint32_t *recorded_choices = NULL;
    size_t recorded_count = SIZE_MAX;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(choices, &recorded_choices, &recorded_count));
    TEST_ASSERT_NULL(recorded_choices);
    TEST_ASSERT_EQUAL_UINT(0U, recorded_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(device, 1U, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_arm_clean_cut(device, 2U, choices));
    choice_driver_destroy(choices);
    fsim_device_destroy(device);

    struct choice_driver *empty_choices = NULL;
    struct fsim_device *unarmed_device = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(NULL, 0U, &empty_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&unarmed_device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR,
                          fsim_device_arm_clean_cut(unarmed_device, 1U, empty_choices));
    const uint8_t byte = 0x00U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(unarmed_device, 0U, &byte, 1U));
    choice_driver_destroy(empty_choices);
    fsim_device_destroy(unarmed_device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cut_before_operation_preserves_bytes_and_reopens);
    RUN_TEST(test_cut_after_operation_keeps_complete_result_in_saved_image);
    RUN_TEST(test_cut_after_erase_persists_complete_sector_and_erase_count);
    RUN_TEST(test_cut_after_read_returns_complete_data_and_interrupts_device);
    RUN_TEST(test_invalid_or_exhausted_cut_choice_does_not_arm_a_cut);
    return UNITY_END();
}
