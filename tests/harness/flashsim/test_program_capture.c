/* Statuses that no test returns: NO_MEMORY, from the host allocations of the capture. A test
 * cannot make the host allocator fail. */

#include <stdbool.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "unity.h"

/* Two sectors of eight bytes, read and programmed in one-byte units. */
static const struct fsim_geometry capture_geometry = {8U, 2U, 1U, 1U};

/* The state before the captured request: bytes 0 and 1 hold 0xF0 and 0xFF, and the rest of the
 * sector is erased. */
static const uint8_t prefix_request[2] = {0xF0U, 0xFFU};

/* The captured request programs four bytes from address 0, as operation 2 of the device. */
static const uint8_t captured_request[4] = {0x0FU, 0x0FU, 0x0FU, 0x0FU};
static const uint64_t captured_operation_index = 2U;

/* A torn program completes two units, and the interrupted third unit takes the unchanged state of
 * each eligible bit, as the draws that follow the first value return 0. */
static const uint32_t completes_two_units[1] = {2U};

/* A torn program completes no unit, and the interrupted first unit programs each eligible bit,
 * since the state 1 is programmed. */
static const uint32_t programs_first_unit[5] = {0U, 1U, 1U, 1U, 1U};

/* The bytes of sector 0 after the prefix, after a torn program that completes two units, and after
 * a torn program that programs the first unit. */
static const uint8_t prefix_bytes[4] = {0xF0U, 0xFFU, 0xFFU, 0xFFU};
static const uint8_t two_units_bytes[4] = {0x00U, 0x0FU, 0xFFU, 0xFFU};
static const uint8_t first_unit_programmed_bytes[4] = {0x00U, 0xFFU, 0xFFU, 0xFFU};

void setUp(void)
{
}

void tearDown(void)
{
}

static struct fsim_device *create_device(void)
{
    struct fsim_device *device = NULL;
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_create(&capture_geometry, &fsim_profile_generic_nor, &device));
    return device;
}

/* Programs the prefix request with no driver attached: it draws nothing. */
static void program_prefix(struct fsim_device *device)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_program(device, 0U, prefix_request, sizeof(prefix_request)));
}

/* Reads the four bytes of sector 0 with a driver that draws nothing, and checks them against
 * `expected`. An interrupted device is reopened first, which keeps its bytes. */
static void assert_sector_bytes(struct fsim_device *device, const uint8_t *expected)
{
    struct choice_driver *driver = NULL;
    uint8_t bytes[4] = {0U};
    bool interrupted = false;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(device, &interrupted));
    if (interrupted) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    }
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, bytes, sizeof(bytes)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    choice_driver_destroy(driver);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, bytes, sizeof(bytes));
}

static void assert_operation_count(const struct fsim_device *device, uint64_t expected)
{
    struct fsim_stats stats = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_UINT64(expected, stats.operation_count);
}

/* Runs the captured request as a torn program whose draws are `values`, on the device as it is. */
static enum fsim_status replay_with(struct fsim_device *device, const uint32_t *values,
                                    size_t value_count)
{
    struct choice_driver *torn_choices = NULL;
    struct choice_driver *driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_prefix(values, value_count, &torn_choices));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, driver));
    const enum fsim_status status = fsim_device_replay_program_capture(device, torn_choices);
    choice_driver_destroy(torn_choices);
    choice_driver_destroy(driver);
    return status;
}

static void test_capture_refuses_its_request_with_a_power_cut_and_changes_nothing(void)
{
    struct fsim_device *device = create_device();
    bool stored = true;
    bool interrupted = true;

    program_prefix(device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_program_capture(device, captured_operation_index));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT,
                          fsim_program(device, 0U, captured_request, sizeof(captured_request)));

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_program_capture_stored(device, &stored));
    TEST_ASSERT_TRUE(stored);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(device, &interrupted));
    TEST_ASSERT_TRUE(interrupted);
    assert_operation_count(device, 1U);
    assert_sector_bytes(device, prefix_bytes);
    fsim_device_destroy(device);
}

static void test_replay_after_restore_matches_a_direct_torn_program(void)
{
    struct fsim_device *reference = create_device();
    struct fsim_device *captured = create_device();
    struct choice_driver *torn_choices = NULL;

    program_prefix(reference);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_prefix(completes_two_units, 1U, &torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              reference, captured_operation_index, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT,
                          fsim_program(reference, 0U, captured_request, sizeof(captured_request)));
    assert_operation_count(reference, 2U);
    assert_sector_bytes(reference, two_units_bytes);
    choice_driver_destroy(torn_choices);
    torn_choices = NULL;

    program_prefix(captured);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_program_capture(captured, captured_operation_index));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT,
                          fsim_program(captured, 0U, captured_request, sizeof(captured_request)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_restore_program_capture(captured));
    assert_operation_count(captured, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, replay_with(captured, completes_two_units, 1U));
    assert_operation_count(captured, 2U);
    assert_sector_bytes(captured, two_units_bytes);

    fsim_device_destroy(captured);
    fsim_device_destroy(reference);
}

static void test_each_replay_after_a_restore_starts_from_the_captured_state(void)
{
    struct fsim_device *device = create_device();

    program_prefix(device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_program_capture(device, captured_operation_index));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT,
                          fsim_program(device, 0U, captured_request, sizeof(captured_request)));

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_restore_program_capture(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, replay_with(device, completes_two_units, 1U));
    assert_operation_count(device, 2U);
    assert_sector_bytes(device, two_units_bytes);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_restore_program_capture(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, replay_with(device, programs_first_unit, 5U));
    assert_operation_count(device, 2U);
    assert_sector_bytes(device, first_unit_programmed_bytes);
    fsim_device_destroy(device);
}

/* The erase counts of the captured state come back on a restore, after a later erase of the same
 * sector: the captured count is 1 and the later erase makes it 2. */
static void test_restore_returns_the_erase_counts_of_the_captured_state(void)
{
    struct fsim_device *device = create_device();
    uint64_t erase_count = 0U;

    program_prefix(device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_program_capture(device, 3U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT,
                          fsim_program(device, 0U, captured_request, sizeof(captured_request)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(device, 0U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(2U, erase_count);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_restore_program_capture(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(device, 0U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(1U, erase_count);
    assert_operation_count(device, 2U);
    fsim_device_destroy(device);
}

static void test_capture_and_replay_refuse_states_they_cannot_use(void)
{
    struct fsim_device *device = create_device();
    bool stored = true;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_restore_program_capture(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_program_capture_stored(device, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_program_capture_stored(device, &stored));
    TEST_ASSERT_FALSE(stored);

    program_prefix(device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_arm_program_capture(device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_program_capture(device, captured_operation_index));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_arm_program_capture(device, captured_operation_index + 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT,
                          fsim_program(device, 0U, captured_request, sizeof(captured_request)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_DEVICE_INTERRUPTED,
                          fsim_device_arm_program_capture(device, captured_operation_index + 1U));
    struct choice_driver *torn_choices = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &torn_choices));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_DEVICE_INTERRUPTED,
        fsim_device_arm_torn_program(device, captured_operation_index + 1U, torn_choices));
    choice_driver_destroy(torn_choices);
    fsim_device_destroy(device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_capture_refuses_its_request_with_a_power_cut_and_changes_nothing);
    RUN_TEST(test_replay_after_restore_matches_a_direct_torn_program);
    RUN_TEST(test_each_replay_after_a_restore_starts_from_the_captured_state);
    RUN_TEST(test_restore_returns_the_erase_counts_of_the_captured_state);
    RUN_TEST(test_capture_and_replay_refuse_states_they_cannot_use);
    return UNITY_END();
}
