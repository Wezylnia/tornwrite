#include <errno.h>
#include <stdio.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "unity.h"

static const char image_path[] = "flashsim-torn-state-image.bin";

/* Removes the image file when it exists; any other failure fails the test. */
static void remove_image_file(void)
{
    if (remove(image_path) != 0 && errno != ENOENT) {
        TEST_FAIL_MESSAGE("could not remove the test image file");
    }
}
static const struct fsim_geometry weak_sector_geometry = {1U, 2U, 1U, 1U};
static const uint32_t torn_erase_states[8] = {0U, 1U, 2U, 0U, 1U, 2U, 0U, 1U};
static const uint8_t initial_weak_sector_bytes[2] = {0xA5U, 0x5AU};
static const struct fsim_geometry torn_program_geometry = {8U, 1U, 1U, 2U};
static const uint32_t torn_program_states[9] = {1U, 1U, 0U, 2U, 1U, 0U, 1U, 2U, 1U};
static const uint8_t torn_program_request[8] = {0x00U, 0xFFU, 0xF0U, 0xCCU,
                                                0x00U, 0x00U, 0x00U, 0x00U};

void setUp(void)
{
}

void tearDown(void)
{
}

static enum fsim_status create_device(const struct fsim_geometry *geometry,
                                      struct fsim_device **device_out)
{
    return fsim_device_create(geometry, &fsim_profile_generic_nor, device_out);
}

static enum fsim_status read_with_driver(struct fsim_device *device, size_t address_bytes,
                                         uint8_t *buffer, size_t length_bytes,
                                         struct choice_driver *choices)
{
    const enum fsim_status attach_status = fsim_device_set_choice_driver(device, choices);
    if (attach_status != FSIM_STATUS_OK) {
        return attach_status;
    }
    const enum fsim_status read_status = fsim_read(device, address_bytes, buffer, length_bytes);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    return read_status;
}

static enum fsim_status program_with_driver(struct fsim_device *device, size_t address_bytes,
                                            const uint8_t *buffer, size_t length_bytes,
                                            struct choice_driver *choices)
{
    const enum fsim_status attach_status = fsim_device_set_choice_driver(device, choices);
    if (attach_status != FSIM_STATUS_OK) {
        return attach_status;
    }
    const enum fsim_status program_status =
        fsim_program(device, address_bytes, buffer, length_bytes);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    return program_status;
}

static enum fsim_status read_with_replay(struct fsim_device *device, const uint32_t *states,
                                         size_t state_count, uint8_t *buffer, size_t length_bytes)
{
    struct choice_driver *choices = NULL;
    const enum choice_status create_status = choice_create_replay(states, state_count, &choices);
    if (create_status != CHOICE_STATUS_OK) {
        return create_status == CHOICE_STATUS_NO_MEMORY ? FSIM_STATUS_NO_MEMORY
                                                        : FSIM_STATUS_CHOICE_ERROR;
    }
    const enum fsim_status read_status =
        read_with_driver(device, 0U, buffer, length_bytes, choices);
    choice_driver_destroy(choices);
    return read_status;
}

static enum fsim_status prepare_torn_erase_device(struct fsim_device **device_out,
                                                  struct choice_driver **choices_out)
{
    *device_out = NULL;
    *choices_out = NULL;
    if (choice_create_replay(torn_erase_states, 8U, choices_out) != CHOICE_STATUS_OK) {
        return FSIM_STATUS_NO_MEMORY;
    }
    enum fsim_status status = create_device(&weak_sector_geometry, device_out);
    if (status == FSIM_STATUS_OK) {
        status = fsim_program(*device_out, 0U, initial_weak_sector_bytes,
                              sizeof(initial_weak_sector_bytes));
    }
    if (status == FSIM_STATUS_OK) {
        status = fsim_device_arm_torn_erase(*device_out, 2U, 0U, *choices_out);
    }
    if (status != FSIM_STATUS_OK) {
        fsim_device_destroy(*device_out);
        choice_driver_destroy(*choices_out);
        *device_out = NULL;
        *choices_out = NULL;
    }
    return status;
}

static enum fsim_status prepare_torn_program_device(struct fsim_device **device_out)
{
    *device_out = NULL;
    struct choice_driver *choices = NULL;
    if (choice_create_replay(torn_program_states, 9U, &choices) != CHOICE_STATUS_OK) {
        return FSIM_STATUS_NO_MEMORY;
    }
    enum fsim_status status = create_device(&torn_program_geometry, device_out);
    if (status == FSIM_STATUS_OK) {
        status = fsim_device_arm_torn_program(*device_out, 1U, choices);
    }
    if (status == FSIM_STATUS_OK) {
        status = fsim_program(*device_out, 0U, torn_program_request, sizeof(torn_program_request));
    }
    choice_driver_destroy(choices);
    if (status != FSIM_STATUS_POWER_CUT && status != FSIM_STATUS_OK) {
        fsim_device_destroy(*device_out);
        *device_out = NULL;
    }
    return status;
}

static void test_torn_program_completes_prefix_and_records_partial_bits(void)
{
    const struct fsim_geometry geometry = {8U, 1U, 1U, 2U};
    const uint32_t selected_states[9] = {1U, 1U, 0U, 2U, 1U, 0U, 1U, 2U, 1U};
    const uint32_t read_states[2] = {1U, 1U};
    const uint8_t requested[8] = {0x00U, 0xFFU, 0xF0U, 0xCCU, 0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t expected[8] = {0x00U, 0xFFU, 0xF6U, 0xDDU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
    uint8_t actual[sizeof(expected)] = {0U};
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;
    struct choice_driver *read_choices = NULL;
    struct fsim_device *device = NULL;

    const enum choice_status choice_status = choice_create_replay(selected_states, 9U, &choices);
    const enum choice_status read_choice_status =
        choice_create_replay(read_states, 2U, &read_choices);
    const enum fsim_status create_status = create_device(&geometry, &device);
    const enum fsim_status arm_status = fsim_device_arm_torn_program(device, 1U, choices);
    const enum fsim_status program_status = fsim_program(device, 0U, requested, sizeof(requested));
    const enum fsim_status stats_status = fsim_device_get_stats(device, &stats);
    const enum fsim_status reopen_status = fsim_device_reopen(device);
    const enum fsim_status read_status =
        read_with_driver(device, 0U, actual, sizeof(actual), read_choices);
    const uint32_t *recorded = NULL;
    uint32_t recorded_values[9] = {0U};
    size_t recorded_count = SIZE_MAX;
    const enum choice_status recorded_status =
        choice_get_recorded(choices, &recorded, &recorded_count);
    if (recorded_status == CHOICE_STATUS_OK && recorded_count == 9U) {
        for (size_t index = 0U; index < recorded_count; ++index) {
            recorded_values[index] = recorded[index];
        }
    }

    choice_driver_destroy(choices);
    choice_driver_destroy(read_choices);
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_status);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, read_choice_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, arm_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, stats_status);
    TEST_ASSERT_EQUAL_UINT64(1U, stats.operation_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, reopen_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_status);
    TEST_ASSERT_EQUAL_UINT(9U, recorded_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(selected_states, recorded_values, 9U);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, actual, sizeof(expected));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, recorded_status);
}

static void test_unstable_bits_return_fresh_values_on_each_read(void)
{
    const uint32_t read_states[6] = {0U, 1U, 1U, 0U, 0U, 1U};
    const uint8_t expected_first[8] = {0x00U, 0xFFU, 0xF2U, 0xDDU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
    const uint8_t expected_second[8] = {0x00U, 0xFFU, 0xF6U, 0xCDU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
    uint8_t first_read[sizeof(expected_first)] = {0U};
    uint8_t second_read[sizeof(expected_second)] = {0U};
    uint8_t repeated_read[sizeof(expected_first)] = {0U};
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;
    struct fsim_device *device = NULL;

    const enum fsim_status setup_status = prepare_torn_program_device(&device);
    const enum fsim_status reopen_status = fsim_device_reopen(device);
    const enum choice_status choice_status = choice_create_replay(read_states, 6U, &choices);
    const enum fsim_status first_status =
        read_with_driver(device, 0U, first_read, sizeof(first_read), choices);
    const enum fsim_status second_status =
        read_with_driver(device, 0U, second_read, sizeof(second_read), choices);
    const enum fsim_status repeated_status =
        read_with_driver(device, 0U, repeated_read, sizeof(repeated_read), choices);
    const enum fsim_status stats_status = fsim_device_get_stats(device, &stats);

    choice_driver_destroy(choices);
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, setup_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, reopen_status);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, first_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, second_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, repeated_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, stats_status);
    TEST_ASSERT_EQUAL_UINT64(4U, stats.operation_count);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_first, first_read, sizeof(first_read));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_second, second_read, sizeof(second_read));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_first, repeated_read, sizeof(repeated_read));
}

static void test_unstable_read_choice_failure_preserves_buffer_and_counter(void)
{
    const uint32_t incomplete_read_states[1] = {0U};
    const uint8_t expected_buffer[8] = {0xA5U, 0xA5U, 0xA5U, 0xA5U, 0xA5U, 0xA5U, 0xA5U, 0xA5U};
    uint8_t actual[sizeof(expected_buffer)] = {0xA5U, 0xA5U, 0xA5U, 0xA5U,
                                               0xA5U, 0xA5U, 0xA5U, 0xA5U};
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;
    struct fsim_device *device = NULL;

    const enum fsim_status setup_status = prepare_torn_program_device(&device);
    const enum fsim_status reopen_status = fsim_device_reopen(device);
    const enum choice_status choice_status =
        choice_create_replay(incomplete_read_states, 1U, &choices);
    const enum fsim_status read_without_choices = fsim_read(device, 0U, actual, sizeof(actual));
    const enum fsim_status read_with_exhausted_choices =
        read_with_driver(device, 0U, actual, sizeof(actual), choices);
    const enum fsim_status stats_status = fsim_device_get_stats(device, &stats);

    choice_driver_destroy(choices);
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, setup_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, reopen_status);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, read_without_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, read_with_exhausted_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, stats_status);
    TEST_ASSERT_EQUAL_UINT64(1U, stats.operation_count);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_buffer, actual, sizeof(actual));
}

/* The torn program leaves bit 2 of byte 2 and bit 4 of byte 3 unstable. Completing that unit with a
 * program outside a weak sector clears its other bits, but the two unstable bits keep choosing
 * their value on each read, in byte and bit order. */
static void test_program_does_not_settle_an_unstable_bit(void)
{
    const uint8_t completion[2] = {0xF0U, 0xCCU};
    const uint32_t read_states[4] = {0U, 1U, 1U, 0U};
    const uint8_t expected_first[8] = {0x00U, 0xFFU, 0xF0U, 0xDCU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
    const uint8_t expected_second[8] = {0x00U, 0xFFU, 0xF4U, 0xCCU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
    uint8_t first_read[sizeof(expected_first)] = {0U};
    uint8_t second_read[sizeof(expected_second)] = {0U};
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;
    struct choice_driver *choices = NULL;
    struct fsim_device *device = NULL;

    const enum fsim_status setup_status = prepare_torn_program_device(&device);
    const enum fsim_status reopen_status = fsim_device_reopen(device);
    const enum fsim_status program_status =
        fsim_program(device, 2U, completion, sizeof(completion));
    const enum choice_status choice_status = choice_create_replay(read_states, 4U, &choices);
    const enum fsim_status first_status =
        read_with_driver(device, 0U, first_read, sizeof(first_read), choices);
    const enum fsim_status second_status =
        read_with_driver(device, 0U, second_read, sizeof(second_read), choices);
    const enum choice_status recorded_status =
        choice_get_recorded(choices, &recorded, &recorded_count);

    choice_driver_destroy(choices);
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, setup_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, reopen_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_status);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, first_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, second_status);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, recorded_status);
    TEST_ASSERT_EQUAL_UINT(4U, recorded_count);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_first, first_read, sizeof(first_read));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_second, second_read, sizeof(second_read));
}

static void test_torn_erase_creates_weak_sector(void)
{
    const uint32_t weak_program_states[6] = {1U, 2U, 0U, 1U, 2U, 0U};
    const uint32_t erase_read_states[2] = {1U, 1U};
    const uint32_t weak_read_states[3] = {1U, 0U, 1U};
    const uint8_t program_zeroes[1] = {0x00U};
    const uint8_t after_torn_erase[2] = {0xEDU, 0x5AU};
    const uint8_t after_weak_program[2] = {0xCCU, 0x5AU};
    uint8_t after_erase_actual[sizeof(initial_weak_sector_bytes)] = {0U};
    uint8_t after_weak_program_actual[sizeof(initial_weak_sector_bytes)] = {0U};
    struct choice_driver *erase_choices = NULL;
    struct choice_driver *program_choices = NULL;
    struct fsim_device *device = NULL;

    const enum fsim_status setup_status = prepare_torn_erase_device(&device, &erase_choices);
    const enum choice_status program_choice_status =
        choice_create_replay(weak_program_states, 6U, &program_choices);
    const enum fsim_status erase_status = fsim_erase_sector(device, 0U);
    const enum fsim_status reopen_status = fsim_device_reopen(device);
    const enum fsim_status read_after_erase_status = read_with_replay(
        device, erase_read_states, 2U, after_erase_actual, sizeof(after_erase_actual));
    const enum fsim_status missing_choice_status = fsim_program(device, 0U, program_zeroes, 1U);
    const enum fsim_status weak_program_status =
        program_with_driver(device, 0U, program_zeroes, 1U, program_choices);
    const enum fsim_status read_after_weak_program_status = read_with_replay(
        device, weak_read_states, 3U, after_weak_program_actual, sizeof(after_weak_program_actual));

    fsim_device_destroy(device);
    choice_driver_destroy(program_choices);
    choice_driver_destroy(erase_choices);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, setup_status);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, program_choice_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, erase_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, reopen_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_after_erase_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(after_torn_erase, after_erase_actual,
                                  sizeof(initial_weak_sector_bytes));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, missing_choice_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, weak_program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_after_weak_program_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(after_weak_program, after_weak_program_actual,
                                  sizeof(initial_weak_sector_bytes));
}

static void test_full_erase_clears_weak_state_and_allows_normal_program(void)
{
    const uint8_t program_zero = 0x00U;
    uint8_t erased_value = 0U;
    uint8_t actual = 0U;
    uint64_t erase_count = UINT64_MAX;
    struct choice_driver *erase_choices = NULL;
    struct fsim_device *device = NULL;

    const enum fsim_status setup_status = prepare_torn_erase_device(&device, &erase_choices);
    const enum fsim_status torn_status = fsim_erase_sector(device, 0U);
    const enum fsim_status reopen_status = fsim_device_reopen(device);
    const enum fsim_status full_erase_status = fsim_erase_sector(device, 0U);
    const enum fsim_status erased_read_status = fsim_read(device, 0U, &erased_value, 1U);
    const enum fsim_status program_status = fsim_program(device, 0U, &program_zero, 1U);
    const enum fsim_status read_status = fsim_read(device, 0U, &actual, 1U);
    const enum fsim_status count_status = fsim_get_erase_count(device, 0U, &erase_count);

    choice_driver_destroy(erase_choices);
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, setup_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, torn_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, reopen_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, full_erase_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, erased_read_status);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, erased_value);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_status);
    TEST_ASSERT_EQUAL_UINT8(0x00U, actual);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, count_status);
    TEST_ASSERT_EQUAL_UINT64(2U, erase_count);
}

static void test_torn_program_choice_exhaustion_preserves_flash(void)
{
    const struct fsim_geometry geometry = {2U, 1U, 1U, 2U};
    const uint32_t incomplete_choices[1] = {0U};
    const uint8_t requested[2] = {0x00U, 0x00U};
    const uint8_t expected[2] = {0xFFU, 0xFFU};
    uint8_t actual[sizeof(expected)] = {0U};
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;
    struct fsim_device *device = NULL;

    const enum choice_status choice_status = choice_create_replay(incomplete_choices, 1U, &choices);
    const enum fsim_status create_status = create_device(&geometry, &device);
    const enum fsim_status arm_status = fsim_device_arm_torn_program(device, 1U, choices);
    const enum fsim_status program_status = fsim_program(device, 0U, requested, sizeof(requested));
    const enum fsim_status stats_status = fsim_device_get_stats(device, &stats);
    const enum fsim_status read_status = fsim_read(device, 0U, actual, sizeof(actual));
    const enum fsim_status followup_program_status =
        fsim_program(device, 0U, requested, sizeof(requested));

    choice_driver_destroy(choices);
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, arm_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, stats_status);
    TEST_ASSERT_EQUAL_UINT64(0U, stats.operation_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, actual, sizeof(expected));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, followup_program_status);
}

static void test_torn_program_rejects_wrong_operation_without_advancing_index(void)
{
    const struct fsim_geometry geometry = {2U, 1U, 1U, 2U};
    const uint32_t selected_states[9] = {0U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
    const uint8_t expected_read_buffer[2] = {0xA5U, 0xA5U};
    const uint8_t requested[2] = {0xF0U, 0x0FU};
    uint8_t read_buffer[sizeof(expected_read_buffer)] = {0xA5U, 0xA5U};
    uint8_t actual[sizeof(requested)] = {0U};
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *choices = NULL;
    struct fsim_device *device = NULL;

    const enum choice_status choice_status = choice_create_replay(selected_states, 9U, &choices);
    const enum fsim_status create_status = create_device(&geometry, &device);
    const enum fsim_status arm_status = fsim_device_arm_torn_program(device, 1U, choices);
    const enum fsim_status wrong_operation_status =
        fsim_read(device, 0U, read_buffer, sizeof(read_buffer));
    const enum fsim_status stats_status = fsim_device_get_stats(device, &stats);
    const enum fsim_status program_status = fsim_program(device, 0U, requested, sizeof(requested));
    const enum fsim_status reopen_status = fsim_device_reopen(device);
    const enum fsim_status actual_read_status = fsim_read(device, 0U, actual, sizeof(actual));

    choice_driver_destroy(choices);
    fsim_device_destroy(device);

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, arm_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, wrong_operation_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, stats_status);
    TEST_ASSERT_EQUAL_UINT64(0U, stats.operation_count);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_read_buffer, read_buffer, sizeof(read_buffer));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, reopen_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, actual_read_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(requested, actual, sizeof(actual));
}

static enum fsim_status create_torn_weak_image(void)
{
    struct choice_driver *choices = NULL;
    struct fsim_device *device = NULL;
    enum fsim_status status = prepare_torn_erase_device(&device, &choices);
    if (status == FSIM_STATUS_OK) {
        status = fsim_erase_sector(device, 0U);
    }
    if (status == FSIM_STATUS_POWER_CUT) {
        status = fsim_device_reopen(device);
    }
    if (status == FSIM_STATUS_OK) {
        status = fsim_device_save_image(device, image_path);
    }
    choice_driver_destroy(choices);
    fsim_device_destroy(device);
    return status;
}

static void test_image_roundtrip_preserves_weak_sector_state(void)
{
    const uint32_t weak_program_states[6] = {1U, 2U, 0U, 1U, 2U, 0U};
    const uint32_t before_read_states[2] = {1U, 0U};
    const uint32_t after_read_states[3] = {1U, 0U, 1U};
    const uint8_t program_zeroes = 0x00U;
    uint8_t before_program = 0U;
    uint8_t after_program = 0U;
    struct choice_driver *program_choices = NULL;
    struct choice_driver *before_read_choices = NULL;
    struct choice_driver *after_read_choices = NULL;
    struct fsim_device *loaded_device = NULL;

    remove_image_file();
    const enum fsim_status setup_status = create_torn_weak_image();
    const enum choice_status program_choice_status =
        choice_create_replay(weak_program_states, 6U, &program_choices);
    const enum choice_status before_choice_status =
        choice_create_replay(before_read_states, 2U, &before_read_choices);
    const enum choice_status after_choice_status =
        choice_create_replay(after_read_states, 3U, &after_read_choices);
    const enum fsim_status load_status = fsim_device_load_image(image_path, &loaded_device);
    const enum fsim_status before_read_status =
        read_with_driver(loaded_device, 0U, &before_program, 1U, before_read_choices);
    const enum fsim_status missing_choice_status =
        fsim_program(loaded_device, 0U, &program_zeroes, 1U);
    const enum fsim_status weak_program_status =
        program_with_driver(loaded_device, 0U, &program_zeroes, 1U, program_choices);
    const enum fsim_status after_read_status =
        read_with_driver(loaded_device, 0U, &after_program, 1U, after_read_choices);

    fsim_device_destroy(loaded_device);
    choice_driver_destroy(after_read_choices);
    choice_driver_destroy(before_read_choices);
    choice_driver_destroy(program_choices);
    remove_image_file();

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, setup_status);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, program_choice_status);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, before_choice_status);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, after_choice_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, load_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, before_read_status);
    TEST_ASSERT_EQUAL_UINT8(0xCDU, before_program);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, missing_choice_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, weak_program_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, after_read_status);
    TEST_ASSERT_EQUAL_UINT8(0xCCU, after_program);
}

static void test_attached_choice_driver_resolves_unstable_reads_until_cleared(void)
{
    const uint32_t read_states[16] = {1U, 0U, 1U, 1U, 0U, 1U, 0U, 0U,
                                      1U, 1U, 0U, 1U, 1U, 0U, 1U, 0U};
    uint8_t buffer[2] = {0U};
    struct fsim_device *device = NULL;
    struct choice_driver *erase_choices = NULL;
    struct choice_driver *read_choices = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, prepare_torn_erase_device(&device, &erase_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(read_states, 16U, &read_choices));

    /* The torn erase leaves bits 2 and 5 of sector 0 unstable while the stored byte is 0xED. Each
     * unstable bit draws one choice in bit order: bit 2 reads 1 and bit 5 reads 0, so the read
     * returns 0xCD and records exactly two choices. The second byte lies in an intact sector. */
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_read(device, 0U, buffer, sizeof(buffer)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, read_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, buffer, sizeof(buffer)));
    TEST_ASSERT_EQUAL_UINT8(0xCDU, buffer[0]);
    TEST_ASSERT_EQUAL_UINT8(0x5AU, buffer[1]);

    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(read_choices, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(2U, recorded_count);
    TEST_ASSERT_EQUAL_UINT32(1U, recorded[0]);
    TEST_ASSERT_EQUAL_UINT32(0U, recorded[1]);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_read(device, 0U, buffer, sizeof(buffer)));

    choice_driver_destroy(read_choices);
    choice_driver_destroy(erase_choices);
    fsim_device_destroy(device);
}

static void test_attached_choice_driver_stays_attached_after_reopen(void)
{
    const uint32_t read_states[2] = {1U, 0U};
    uint8_t buffer[2] = {0U};
    struct fsim_device *device = NULL;
    struct choice_driver *erase_choices = NULL;
    struct choice_driver *read_choices = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, prepare_torn_erase_device(&device, &erase_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(read_states, 2U, &read_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, read_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, buffer, sizeof(buffer)));
    TEST_ASSERT_EQUAL_UINT8(0xCDU, buffer[0]);
    TEST_ASSERT_EQUAL_UINT8(0x5AU, buffer[1]);

    choice_driver_destroy(read_choices);
    choice_driver_destroy(erase_choices);
    fsim_device_destroy(device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_attached_choice_driver_resolves_unstable_reads_until_cleared);
    RUN_TEST(test_attached_choice_driver_stays_attached_after_reopen);
    RUN_TEST(test_torn_program_completes_prefix_and_records_partial_bits);
    RUN_TEST(test_unstable_bits_return_fresh_values_on_each_read);
    RUN_TEST(test_unstable_read_choice_failure_preserves_buffer_and_counter);
    RUN_TEST(test_program_does_not_settle_an_unstable_bit);
    RUN_TEST(test_torn_erase_creates_weak_sector);
    RUN_TEST(test_full_erase_clears_weak_state_and_allows_normal_program);
    RUN_TEST(test_torn_program_choice_exhaustion_preserves_flash);
    RUN_TEST(test_torn_program_rejects_wrong_operation_without_advancing_index);
    RUN_TEST(test_image_roundtrip_preserves_weak_sector_state);
    return UNITY_END();
}
