#include <errno.h>
#include <stdint.h>
#include <stdio.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "unity.h"

static const char image_path[] = "flashsim-resolution-image-test.bin";
static const struct fsim_geometry byte_geometry = {16U, 2U, 1U, 1U};
static const struct fsim_geometry four_byte_unit_geometry = {16U, 2U, 1U, 4U};

void setUp(void)
{
}

void tearDown(void)
{
}

/* Removes the image file when it exists; any other failure fails the test. */
static void remove_image_file(void)
{
    if (remove(image_path) != 0 && errno != ENOENT) {
        TEST_FAIL_MESSAGE("could not remove the test image file");
    }
}

static enum fsim_status create_device(const struct fsim_geometry *geometry,
                                      struct fsim_device **device_out)
{
    return fsim_device_create(geometry, &fsim_profile_generic_nor, device_out);
}

static struct choice_driver *create_replay(const uint32_t *values, size_t value_count)
{
    struct choice_driver *driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(values, value_count, &driver));
    return driver;
}

static uint64_t state_digest(const struct fsim_device *device)
{
    uint64_t digest = 0U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device, &digest));
    return digest;
}

static enum fsim_status read_with_driver(struct fsim_device *device, size_t address_bytes,
                                         uint8_t *buffer, size_t length_bytes,
                                         struct choice_driver *choices)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    const enum fsim_status read_status = fsim_read(device, address_bytes, buffer, length_bytes);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    return read_status;
}

static enum fsim_status program_with_driver(struct fsim_device *device, size_t address_bytes,
                                            const uint8_t *buffer, size_t length_bytes,
                                            struct choice_driver *choices)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    const enum fsim_status program_status =
        fsim_program(device, address_bytes, buffer, length_bytes);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    return program_status;
}

static void assert_recorded_choices(const struct choice_driver *driver, const uint32_t *values,
                                    const uint32_t *bounds, size_t count)
{
    const uint32_t *recorded_values = NULL;
    const uint32_t *recorded_bounds = NULL;
    size_t recorded_count = SIZE_MAX;
    size_t bound_count = SIZE_MAX;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded_values, &recorded_count));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_bounds(driver, &recorded_bounds, &bound_count));
    TEST_ASSERT_EQUAL_UINT(count, recorded_count);
    TEST_ASSERT_EQUAL_UINT(count, bound_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(values, recorded_values, count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(bounds, recorded_bounds, count);
}

/* Interrupts a one-byte program of `requested` at `address` before its unit completes, so the
 * eligible bits of that byte are deferred. The cut is armed at the next operation of the device.
 * The device is reopened; the caller sets resolution. */
static void defer_byte_at(struct fsim_device *device, size_t address, uint8_t requested)
{
    const uint32_t completed_units[1] = {0U};
    const uint8_t request_bytes[1] = {requested};
    struct choice_driver *torn_choices = create_replay(completed_units, 1U);
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              device, stats.operation_count + 1U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, address, request_bytes, 1U));
    choice_driver_destroy(torn_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
}

/* Interrupts a one-byte program of `requested` at address 0, as defer_byte_at does. */
static void defer_first_byte(struct fsim_device *device, uint8_t requested)
{
    defer_byte_at(device, 0U, requested);
}

static void test_resolve_at_first_access_accepts_a_fresh_device(void)
{
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 3U));
    fsim_device_destroy(device);
}

static void test_resolve_at_first_access_refuses_a_null_device(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_resolve_at_first_access(NULL, 0U));
}

static void test_resolve_at_first_access_refuses_a_device_that_ran_an_operation(void)
{
    const uint8_t value = 0xA5U;
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, &value, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_resolve_at_first_access(device, 0U));
    fsim_device_destroy(device);
}

static void test_torn_program_defers_eligible_bits_until_first_read(void)
{
    const uint32_t read_states[1] = {0U};
    const uint32_t read_bounds[1] = {3U};
    uint8_t buffer[1] = {0U};
    struct choice_driver *read_choices = NULL;
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 0U));
    defer_first_byte(device, 0x00U);

    read_choices = create_replay(read_states, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 0U, buffer, 1U, read_choices));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, buffer[0]);
    assert_recorded_choices(read_choices, read_states, read_bounds, 1U);
    choice_driver_destroy(read_choices);
    fsim_device_destroy(device);
}

static void test_deferred_byte_takes_the_programmed_state_on_first_read(void)
{
    const uint32_t read_states[1] = {1U};
    const uint32_t read_bounds[1] = {3U};
    uint8_t buffer[1] = {0xEEU};
    struct choice_driver *read_choices = NULL;
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 0U));
    defer_first_byte(device, 0x00U);

    read_choices = create_replay(read_states, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 0U, buffer, 1U, read_choices));
    TEST_ASSERT_EQUAL_UINT8(0x00U, buffer[0]);
    assert_recorded_choices(read_choices, read_states, read_bounds, 1U);
    choice_driver_destroy(read_choices);
    fsim_device_destroy(device);
}

static void test_deferred_byte_with_unstable_state_draws_state_then_one_shared_value(void)
{
    const uint32_t read_states[3] = {2U, 0U, 1U};
    const uint32_t read_bounds[3] = {3U, 2U, 2U};
    uint8_t first[1] = {0U};
    uint8_t second[1] = {0U};
    struct choice_driver *read_choices = NULL;
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 2U));
    defer_first_byte(device, 0x00U);

    read_choices = create_replay(read_states, 3U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 0U, first, 1U, read_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 0U, second, 1U, read_choices));
    TEST_ASSERT_EQUAL_UINT8(0x00U, first[0]);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, second[0]);
    assert_recorded_choices(read_choices, read_states, read_bounds, 3U);
    choice_driver_destroy(read_choices);
    fsim_device_destroy(device);
}

static void test_each_deferred_byte_draws_one_state_in_address_order(void)
{
    const uint8_t requested[4] = {0x00U, 0x0FU, 0xF0U, 0x00U};
    const uint32_t completed_units[1] = {0U};
    const uint32_t read_states[5] = {1U, 0U, 2U, 0U, 1U};
    const uint32_t read_bounds[5] = {3U, 3U, 3U, 2U, 3U};
    const uint8_t expected[4] = {0x00U, 0xFFU, 0xF0U, 0x00U};
    uint8_t actual[4] = {0U};
    struct choice_driver *torn_choices = create_replay(completed_units, 1U);
    struct choice_driver *read_choices = create_replay(read_states, 5U);
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&four_byte_unit_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(device, 1U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 0U, requested, 4U));
    choice_driver_destroy(torn_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 0U, actual, 4U, read_choices));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, actual, 4U);
    assert_recorded_choices(read_choices, read_states, read_bounds, 5U);
    choice_driver_destroy(read_choices);
    fsim_device_destroy(device);
}

/* Programs 0x0F over a deferred byte whose first access draws `state`, and returns the byte read
 * back afterwards. The program's own draw is the only one that the driver supplies. */
static uint8_t program_over_deferred_byte(uint32_t state)
{
    const uint32_t program_states[1] = {state};
    const uint32_t program_bounds[1] = {3U};
    const uint8_t program_value[1] = {0x0FU};
    uint8_t actual[1] = {0U};
    struct choice_driver *program_choices = create_replay(program_states, 1U);
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 0U));
    defer_first_byte(device, 0x00U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          program_with_driver(device, 0U, program_value, 1U, program_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, actual, 1U));
    assert_recorded_choices(program_choices, program_states, program_bounds, 1U);
    choice_driver_destroy(program_choices);
    fsim_device_destroy(device);
    return actual[0];
}

static void test_program_over_deferred_byte_resolves_it_as_unchanged_first(void)
{
    TEST_ASSERT_EQUAL_UINT8(0x0FU, program_over_deferred_byte(0U));
}

static void test_program_over_deferred_byte_resolves_it_as_programmed_first(void)
{
    TEST_ASSERT_EQUAL_UINT8(0x00U, program_over_deferred_byte(1U));
}

static void test_read_of_deferred_byte_without_driver_changes_nothing(void)
{
    const uint32_t read_states[1] = {1U};
    const uint32_t read_bounds[1] = {3U};
    uint8_t buffer[1] = {0xEEU};
    uint64_t digest_before = 0U;
    struct choice_driver *read_choices = NULL;
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 0U));
    defer_first_byte(device, 0x00U);
    digest_before = state_digest(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_read(device, 0U, buffer, 1U));
    TEST_ASSERT_EQUAL_UINT8(0xEEU, buffer[0]);
    TEST_ASSERT_EQUAL_UINT64(digest_before, state_digest(device));

    read_choices = create_replay(read_states, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 0U, buffer, 1U, read_choices));
    TEST_ASSERT_EQUAL_UINT8(0x00U, buffer[0]);
    assert_recorded_choices(read_choices, read_states, read_bounds, 1U);
    choice_driver_destroy(read_choices);
    fsim_device_destroy(device);
}

static void test_zero_change_bound_keeps_the_first_read_value(void)
{
    const uint32_t read_states[2] = {2U, 0U};
    const uint32_t read_bounds[2] = {3U, 2U};
    uint8_t buffer[1] = {0U};
    struct choice_driver *read_choices = NULL;
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 0U));
    defer_first_byte(device, 0x00U);

    read_choices = create_replay(read_states, 2U);
    for (size_t read_index = 0U; read_index < 3U; ++read_index) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                              read_with_driver(device, 0U, buffer, 1U, read_choices));
        TEST_ASSERT_EQUAL_UINT8(0x00U, buffer[0]);
    }
    assert_recorded_choices(read_choices, read_states, read_bounds, 2U);
    choice_driver_destroy(read_choices);
    fsim_device_destroy(device);
}

static void test_value_changes_stop_at_the_bound(void)
{
    const uint32_t read_states[4] = {2U, 0U, 1U, 0U};
    const uint32_t read_bounds[3] = {3U, 2U, 2U};
    uint8_t buffer[1] = {0U};
    struct choice_driver *read_choices = NULL;
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 1U));
    defer_first_byte(device, 0x00U);

    read_choices = create_replay(read_states, 4U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 0U, buffer, 1U, read_choices));
    TEST_ASSERT_EQUAL_UINT8(0x00U, buffer[0]);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 0U, buffer, 1U, read_choices));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, buffer[0]);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 0U, buffer, 1U, read_choices));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, buffer[0]);
    assert_recorded_choices(read_choices, read_states, read_bounds, 3U);
    choice_driver_destroy(read_choices);
    fsim_device_destroy(device);
}

/* The device counts value changes over all its bytes. With a bound of 1, the value change of byte 0
 * uses the whole budget, so byte 1 keeps its first value on its next read, without a draw. The
 * five draws are the state and the first value of each byte, then the value change of byte 0. */
static void test_value_change_budget_is_shared_by_every_byte_of_the_device(void)
{
    const uint32_t draws[5] = {2U, 0U, 2U, 0U, 1U};
    const uint32_t bounds[5] = {3U, 2U, 3U, 2U, 2U};
    uint8_t buffer[1] = {0U};
    struct choice_driver *read_choices = NULL;
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 1U));
    defer_byte_at(device, 0U, 0x00U);
    defer_byte_at(device, 1U, 0x00U);

    read_choices = create_replay(draws, 5U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 0U, buffer, 1U, read_choices));
    TEST_ASSERT_EQUAL_UINT8(0x00U, buffer[0]);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 1U, buffer, 1U, read_choices));
    TEST_ASSERT_EQUAL_UINT8(0x00U, buffer[0]);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 0U, buffer, 1U, read_choices));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, buffer[0]);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 1U, buffer, 1U, read_choices));
    TEST_ASSERT_EQUAL_UINT8(0x00U, buffer[0]);
    assert_recorded_choices(read_choices, draws, bounds, 5U);
    choice_driver_destroy(read_choices);
    fsim_device_destroy(device);
}

static void test_complete_erase_clears_deferred_bits_without_a_draw(void)
{
    uint8_t buffer[1] = {0U};
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 0U));
    defer_first_byte(device, 0x00U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, buffer, 1U));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, buffer[0]);
    fsim_device_destroy(device);
}

static void test_torn_erase_resolves_deferred_bytes_of_its_sector_first(void)
{
    const uint32_t state_values[1] = {1U};
    const uint32_t state_bounds[1] = {3U};
    uint32_t erase_states[128] = {0U};
    uint8_t actual[2] = {0U};
    struct choice_driver *state_choices = create_replay(state_values, 1U);
    struct choice_driver *erase_choices = NULL;
    struct fsim_device *device = NULL;

    for (size_t bit_index = 0U; bit_index < 128U; ++bit_index) {
        erase_states[bit_index] = 1U;
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 0U));
    defer_first_byte(device, 0x00U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, state_choices));
    erase_choices = create_replay(erase_states, 128U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(device, 2U, 0U, erase_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, 0U));
    choice_driver_destroy(erase_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, actual, 2U));
    TEST_ASSERT_EQUAL_UINT8(0x00U, actual[0]);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, actual[1]);
    assert_recorded_choices(state_choices, state_values, state_bounds, 1U);
    choice_driver_destroy(state_choices);
    fsim_device_destroy(device);
}

static void test_completed_torn_erase_clears_last_read_values(void)
{
    const uint32_t read_states[2] = {2U, 0U};
    const uint32_t state_values[1] = {2U};
    uint32_t erase_states[128] = {0U};
    uint8_t buffer[1] = {0U};
    uint64_t read_then_erase_digest = 0U;
    uint64_t erase_only_digest = 0U;
    struct choice_driver *read_choices = NULL;
    struct choice_driver *state_choices = NULL;
    struct choice_driver *erase_choices = NULL;
    struct fsim_device *read_device = NULL;
    struct fsim_device *erase_device = NULL;

    for (size_t bit_index = 0U; bit_index < 128U; ++bit_index) {
        erase_states[bit_index] = 1U;
    }

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &read_device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(read_device, 0U));
    defer_first_byte(read_device, 0x00U);
    read_choices = create_replay(read_states, 2U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_with_driver(read_device, 0U, buffer, 1U, read_choices));
    choice_driver_destroy(read_choices);
    erase_choices = create_replay(erase_states, 128U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(read_device, 3U, 0U, erase_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(read_device, 0U));
    choice_driver_destroy(erase_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(read_device));
    read_then_erase_digest = state_digest(read_device);
    fsim_device_destroy(read_device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &erase_device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(erase_device, 0U));
    defer_first_byte(erase_device, 0x00U);
    state_choices = create_replay(state_values, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_set_choice_driver(erase_device, state_choices));
    erase_choices = create_replay(erase_states, 128U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(erase_device, 2U, 0U, erase_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(erase_device, 0U));
    choice_driver_destroy(erase_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(erase_device));
    erase_only_digest = state_digest(erase_device);
    choice_driver_destroy(state_choices);
    fsim_device_destroy(erase_device);

    TEST_ASSERT_EQUAL_UINT64(erase_only_digest, read_then_erase_digest);
}

static void test_digest_separates_pending_outcomes_and_ignores_counters(void)
{
    uint8_t buffer[1] = {0U};
    uint64_t first_digest = 0U;
    uint64_t other_pending_digest = 0U;
    uint64_t later_digest = 0U;
    struct fsim_device *first = NULL;
    struct fsim_device *other = NULL;
    struct fsim_device *later = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &first));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(first, 0U));
    defer_first_byte(first, 0x00U);
    first_digest = state_digest(first);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &other));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(other, 0U));
    defer_first_byte(other, 0x0FU);
    other_pending_digest = state_digest(other);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &later));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(later, 0U));
    defer_first_byte(later, 0x00U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(later, 1U, buffer, 1U));
    later_digest = state_digest(later);

    /* Each digest is the FNV-1a 64 of the device's 32 stored bytes (0xFF: the cut completed no
     * unit), its 32 unstable masks (0), its 32 deferred masks, its 32 last read values (0: none
     * read), its two weak-sector flags (0), the four bytes of its value-change count (0) and its
     * interrupted flag (0 after the reopen). Only the deferred mask of byte 0 differs: 0xFF for the
     * request 0x00 and 0xF0 for the request 0x0F, the bits that are one before the program and zero
     * in its request. The literals were computed from that byte layout outside the code under test.
     * The read of the stable byte 1 changes the operation count of `later`, which the digest leaves
     * out. */
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0xE141F50C78AABDDE), first_digest);
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x25125FF61D801897), other_pending_digest);
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0xE141F50C78AABDDE), later_digest);
    fsim_device_destroy(first);
    fsim_device_destroy(other);
    fsim_device_destroy(later);
}

static void test_save_image_refuses_a_device_in_resolution_mode(void)
{
    FILE *file = NULL;
    struct fsim_device *device = NULL;

    remove_image_file();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 0U));
    defer_first_byte(device, 0x00U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_save_image(device, image_path));
    file = fopen(image_path, "rb");
    if (file != NULL) {
        /* The handle only tests that the file exists; its close result is ignored. */
        (void)fclose(file);
        remove_image_file();
    }
    TEST_ASSERT_NULL(file);
    fsim_device_destroy(device);
}

/* Tears an erase of sector 0 with every bit unchanged, which marks the sector weak. */
static void mark_sector_zero_weak(struct fsim_device *device)
{
    uint32_t erase_states[128] = {0U};
    for (size_t bit_index = 0U; bit_index < 128U; ++bit_index) {
        erase_states[bit_index] = 1U;
    }
    struct choice_driver *erase_choices = create_replay(erase_states, 128U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(device, 1U, 0U, erase_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, 0U));
    choice_driver_destroy(erase_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
}

static void test_torn_program_in_a_weak_sector_draws_each_bit_in_resolution_mode(void)
{
    const uint32_t torn_states[9] = {0U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
    const uint32_t torn_bounds[9] = {1U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U};
    const uint8_t requested[1] = {0x00U};
    uint8_t actual[1] = {0xEEU};
    struct choice_driver *torn_choices = create_replay(torn_states, 9U);
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 0U));
    mark_sector_zero_weak(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(device, 2U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 0U, requested, 1U));
    assert_recorded_choices(torn_choices, torn_states, torn_bounds, 9U);
    choice_driver_destroy(torn_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, actual, 1U));
    TEST_ASSERT_EQUAL_UINT8(0x00U, actual[0]);
    fsim_device_destroy(device);
}

static void test_program_over_deferred_byte_without_a_driver_changes_nothing(void)
{
    const uint8_t value[1] = {0x0FU};
    uint64_t digest_before = 0U;
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 0U));
    defer_first_byte(device, 0x00U);
    digest_before = state_digest(device);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_program(device, 0U, value, 1U));
    TEST_ASSERT_EQUAL_UINT64(digest_before, state_digest(device));
    fsim_device_destroy(device);
}

static void test_torn_erase_without_a_driver_restores_deferred_bytes(void)
{
    uint32_t erase_states[128] = {0U};
    uint64_t digest_before = 0U;
    struct choice_driver *erase_choices = NULL;
    struct fsim_device *device = NULL;

    for (size_t bit_index = 0U; bit_index < 128U; ++bit_index) {
        erase_states[bit_index] = 1U;
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 0U));
    defer_first_byte(device, 0x00U);
    digest_before = state_digest(device);

    erase_choices = create_replay(erase_states, 128U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(device, 2U, 0U, erase_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_UINT64(digest_before, state_digest(device));
    choice_driver_destroy(erase_choices);
    fsim_device_destroy(device);
}

static void test_value_change_count_survives_a_reopen(void)
{
    const uint32_t read_states[3] = {2U, 0U, 1U};
    const uint32_t completed_units[1] = {0U};
    const uint32_t later_read_states[1] = {0U};
    const uint8_t requested[1] = {0x00U};
    uint8_t buffer[1] = {0U};
    size_t recorded_count = SIZE_MAX;
    const uint32_t *recorded = NULL;
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *read_choices = create_replay(read_states, 3U);
    struct choice_driver *torn_choices = create_replay(completed_units, 1U);
    struct choice_driver *later_choices = create_replay(later_read_states, 1U);
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&byte_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 1U));
    defer_first_byte(device, 0x00U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 0U, buffer, 1U, read_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 0U, buffer, 1U, read_choices));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, buffer[0]);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              device, stats.operation_count + 1U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 1U, requested, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_driver(device, 0U, buffer, 1U, later_choices));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, buffer[0]);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(later_choices, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(0U, recorded_count);

    choice_driver_destroy(later_choices);
    choice_driver_destroy(torn_choices);
    choice_driver_destroy(read_choices);
    fsim_device_destroy(device);
}

static void test_read_that_fails_after_resolving_a_byte_restores_the_range(void)
{
    const uint8_t requested[4] = {0x00U, 0x0FU, 0xF0U, 0x00U};
    const uint32_t completed_units[1] = {0U};
    const uint32_t read_states[1] = {1U};
    uint8_t buffer[4] = {0xEEU, 0xEEU, 0xEEU, 0xEEU};
    uint64_t digest_before = 0U;
    struct choice_driver *torn_choices = create_replay(completed_units, 1U);
    struct choice_driver *read_choices = create_replay(read_states, 1U);
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_device(&four_byte_unit_geometry, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(device, 1U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 0U, requested, 4U));
    choice_driver_destroy(torn_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    digest_before = state_digest(device);

    /* The first byte resolves from the only value; the second byte then finds no value left. */
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR,
                          read_with_driver(device, 0U, buffer, 4U, read_choices));
    TEST_ASSERT_EQUAL_UINT64(digest_before, state_digest(device));
    TEST_ASSERT_EQUAL_UINT8(0xEEU, buffer[0]);
    TEST_ASSERT_EQUAL_UINT8(0xEEU, buffer[3]);
    choice_driver_destroy(read_choices);
    fsim_device_destroy(device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_resolve_at_first_access_accepts_a_fresh_device);
    RUN_TEST(test_resolve_at_first_access_refuses_a_null_device);
    RUN_TEST(test_resolve_at_first_access_refuses_a_device_that_ran_an_operation);
    RUN_TEST(test_torn_program_defers_eligible_bits_until_first_read);
    RUN_TEST(test_deferred_byte_takes_the_programmed_state_on_first_read);
    RUN_TEST(test_deferred_byte_with_unstable_state_draws_state_then_one_shared_value);
    RUN_TEST(test_each_deferred_byte_draws_one_state_in_address_order);
    RUN_TEST(test_program_over_deferred_byte_resolves_it_as_unchanged_first);
    RUN_TEST(test_program_over_deferred_byte_resolves_it_as_programmed_first);
    RUN_TEST(test_read_of_deferred_byte_without_driver_changes_nothing);
    RUN_TEST(test_zero_change_bound_keeps_the_first_read_value);
    RUN_TEST(test_value_changes_stop_at_the_bound);
    RUN_TEST(test_value_change_budget_is_shared_by_every_byte_of_the_device);
    RUN_TEST(test_complete_erase_clears_deferred_bits_without_a_draw);
    RUN_TEST(test_torn_erase_resolves_deferred_bytes_of_its_sector_first);
    RUN_TEST(test_completed_torn_erase_clears_last_read_values);
    RUN_TEST(test_digest_separates_pending_outcomes_and_ignores_counters);
    RUN_TEST(test_save_image_refuses_a_device_in_resolution_mode);
    RUN_TEST(test_torn_program_in_a_weak_sector_draws_each_bit_in_resolution_mode);
    RUN_TEST(test_program_over_deferred_byte_without_a_driver_changes_nothing);
    RUN_TEST(test_torn_erase_without_a_driver_restores_deferred_bytes);
    RUN_TEST(test_value_change_count_survives_a_reopen);
    RUN_TEST(test_read_that_fails_after_resolving_a_byte_restores_the_range);
    return UNITY_END();
}
