#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <littlefs_kv/scan_target.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

#include "scan_internal.h"

/* Held reads in a scan case. A case that holds reads keeps the value of each unstable byte that a
 * read has drawn until a new library instance binds to its device, which releases every hold. The
 * last program unit of the device, bytes 2032 to 2047 of 8 sectors of 256 bytes, is erased and no
 * library has written it, so a torn program of 0x00 that completes no unit defers the eight bits
 * of each of its 16 bytes. The first read of the unit draws the state of each byte in order: the
 * state 0, unchanged, for the first 15, which stay 0xFF, then the state 2, unstable, for the last,
 * and a value for it: the value 0 reads 0x00 and the value 1 reads 0xFF. Statuses that no test
 * returns: DEVICE_ERROR from the device calls of a case that a valid campaign creates, which the
 * simulator does not refuse. */

enum { UNIT_ADDRESS = 2032, UNIT_BYTES = 16 };

void setUp(void)
{
}

void tearDown(void)
{
}

/* Reads the last unit with `values` as the choice driver of the device, or with no driver when
 * `values` is NULL. Checks that the first 15 bytes read 0xFF, the value of the last byte, and the
 * number of values drawn. */
static void expect_read(struct fsim_device *device, const uint32_t *values, size_t value_count,
                        uint8_t expected_last_value, size_t expected_drawn)
{
    struct choice_driver *choices = NULL;
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;
    uint8_t read_values[UNIT_BYTES] = {0U};

    if (values != NULL) {
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                              choice_create_replay(values, value_count, &choices));
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, UNIT_ADDRESS, read_values, UNIT_BYTES));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    if (choices != NULL) {
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                              choice_get_recorded(choices, &recorded, &recorded_count));
        choice_driver_destroy(choices);
    }
    for (size_t index = 0U; index < UNIT_BYTES - 1U; ++index) {
        TEST_ASSERT_EQUAL_HEX8(0xFFU, read_values[index]);
    }
    TEST_ASSERT_EQUAL_HEX8(expected_last_value, read_values[UNIT_BYTES - 1U]);
    TEST_ASSERT_EQUAL_UINT(expected_drawn, recorded_count);
}

/* Defers the last program unit of the device with a torn program of 0x00 that completes no unit. */
static void defer_last_unit(struct fsim_device *device)
{
    const uint32_t no_unit_completed[1] = {0U};
    const uint8_t zeros[UNIT_BYTES] = {0U};
    struct fsim_byte_state state = {0U, 0U, 0U, FSIM_LAST_READ_NONE};
    struct fsim_stats stats = {0U, 0U};
    struct choice_driver *torn_choices = NULL;

    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_get_byte_state(device, UNIT_ADDRESS + UNIT_BYTES - 1U, &state));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, state.stored_value);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(no_unit_completed, 1U, &torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              device, stats.operation_count + 1U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT,
                          fsim_program(device, UNIT_ADDRESS, zeros, UNIT_BYTES));
    choice_driver_destroy(torn_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
}

/* The case holds reads. The last byte read once keeps its value for the second read, which has no
 * driver. A new library instance releases the hold, and the next read draws the value 1 for it:
 * 0xFF, one value drawn. */
static void test_a_new_library_instance_releases_the_held_reads_of_a_case(void)
{
    const uint32_t unchanged_bytes_then_unstable_then_zero[17] = {
        0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 2U, 0U};
    const uint32_t one[1] = {1U};
    const struct scan_campaign campaign = {.target = littlefs_scan_target(),
                                           .geometry = {.sector_size_bytes = 256U,
                                                        .sector_count = 8U,
                                                        .read_unit_bytes = 16U,
                                                        .program_unit_bytes = 16U}};
    struct scan_case scan_case = {0};

    scan_case.resolve_at_first_access = true;
    scan_case.max_value_changes = 1U;
    scan_case.hold_reads_until_released = true;
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_case_create(&campaign, UINT64_C(0x20261114), NULL, &scan_case));
    defer_last_unit(scan_case.device);
    expect_read(scan_case.device, unchanged_bytes_then_unstable_then_zero, 17U, 0x00U, 17U);
    expect_read(scan_case.device, NULL, 0U, 0x00U, 0U);
    scan_destroy_adapter(&scan_case);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_create_adapter(&scan_case, NULL));
    expect_read(scan_case.device, one, 1U, 0xFFU, 1U);
    scan_case_destroy(&scan_case);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_new_library_instance_releases_the_held_reads_of_a_case);
    return UNITY_END();
}
