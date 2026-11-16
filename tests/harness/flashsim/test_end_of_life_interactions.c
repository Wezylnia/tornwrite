#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <unity.h>

#include "end_of_life_fixture.h"

/* The end-of-life choice beside the other faults: a torn operation and a clean cut that fall on a
 * worn sector, a cut armed for a later operation, and a device that resolves at first access.
 *
 * Statuses that no test returns: NO_MEMORY and COUNTER_OVERFLOW, which these paths share with the
 * operations whose tests (flashsim.core, flashsim.torn_ops) reach them.
 *
 * Every test uses the device of end_of_life_fixture.h at the endurance 1, whose sector 0 has been
 * erased once, and a reference device of the generic profile that has had the same operations. */

static const uint8_t four_zeros[4] = {0x00U, 0x00U, 0x00U, 0x00U};

static struct end_of_life_fixture fixture;

void setUp(void)
{
    fixture = (struct end_of_life_fixture){0};
}

void tearDown(void)
{
    eol_release(&fixture);
}

/* Creates the device and the reference and erases sector 0 of both once. */
static void create_worn_pair(void)
{
    eol_create(&fixture, 1U);
    eol_create_reference(&fixture);
    eol_erase_times(&fixture, 0U, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(fixture.reference, 0U));
}

/* An end-of-life driver that holds only the failing outcome: any draw of it is a draw too many. */
static void drive_with_failing_outcome(void)
{
    static const uint32_t failing[1] = {EOL_FAILS};

    eol_drive(&fixture, failing, 1U);
}

/* A torn erase at operation 2 takes precedence over the end-of-life choice: the erase of the worn
 * sector makes no draw from the device's driver, and the state equals that of the same torn erase
 * on the reference. */
static void test_torn_erase_of_a_worn_sector_makes_no_end_of_life_choice(void)
{
    static const uint32_t torn_states[32] = {EOL_ERASE_STATES};

    create_worn_pair();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(fixture.reference, 2U, 0U,
                                                     eol_fault_driver(&fixture, torn_states, 32U)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(fixture.reference, 0U));
    drive_with_failing_outcome();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(fixture.device, 2U, 0U,
                                                     eol_fault_driver(&fixture, torn_states, 32U)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(fixture.device, 0U));
    eol_assert_draw_count(&fixture, 0U);
    eol_assert_erase_count(&fixture, 0U, 2U);
    eol_assert_stats(&fixture, 2U, 20U);
    eol_assert_interrupted(&fixture, true);
    TEST_ASSERT_EQUAL_UINT64(eol_digest(fixture.reference), eol_digest(fixture.device));
}

/* A torn program at operation 2 takes precedence over the end-of-life choice. It completes 2 units
 * and draws the eight states of the third byte. */
static void test_torn_program_of_a_worn_sector_makes_no_end_of_life_choice(void)
{
    static const uint32_t torn_states[1 + 8] = {2U, EOL_PROGRAM_STATES};

    create_worn_pair();
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_arm_torn_program(fixture.reference, 2U,
                                                     eol_fault_driver(&fixture, torn_states, 9U)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT,
                          fsim_program(fixture.reference, 0U, four_zeros, 4U));
    drive_with_failing_outcome();
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_arm_torn_program(fixture.device, 2U,
                                                     eol_fault_driver(&fixture, torn_states, 9U)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(fixture.device, 0U, four_zeros, 4U));
    eol_assert_draw_count(&fixture, 0U);
    eol_assert_stats(&fixture, 2U, 18U);
    eol_assert_interrupted(&fixture, true);
    TEST_ASSERT_EQUAL_UINT64(eol_digest(fixture.reference), eol_digest(fixture.device));
}

/* A clean cut before the erase stops it before its end-of-life choice: no draw, no count, no time,
 * and the device is interrupted. */
static void test_clean_cut_before_a_worn_erase_makes_no_end_of_life_choice(void)
{
    static const uint32_t phase_before[1] = {0U};

    create_worn_pair();
    drive_with_failing_outcome();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_clean_cut(fixture.device, 2U,
                                                    eol_fault_driver(&fixture, phase_before, 1U)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(fixture.device, 0U));
    eol_assert_draw_count(&fixture, 0U);
    eol_assert_erase_count(&fixture, 0U, 1U);
    eol_assert_stats(&fixture, 1U, 10U);
    eol_assert_interrupted(&fixture, true);
}

/* A clean cut after an erase that fails reports the power cut, and the erase has failed: the state
 * equals that of a torn erase with the same 32 states, and the status of the operation is the
 * power cut. */
static void test_clean_cut_after_a_failed_erase_reports_the_power_cut(void)
{
    static const uint32_t failing_erase[1 + 32] = {EOL_FAILS, EOL_ERASE_STATES};
    static const uint32_t torn_states[32] = {EOL_ERASE_STATES};
    static const uint32_t phase_after[1] = {1U};
    enum fsim_status status = FSIM_STATUS_OK;

    create_worn_pair();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(fixture.reference, 2U, 0U,
                                                     eol_fault_driver(&fixture, torn_states, 32U)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(fixture.reference, 0U));
    eol_drive(&fixture, failing_erase, 33U);
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_clean_cut(fixture.device, 2U, eol_fault_driver(&fixture, phase_after, 1U)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(fixture.device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_get_last_operation_status(fixture.device, &status));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, status);
    eol_assert_erase_count(&fixture, 0U, 2U);
    eol_assert_stats(&fixture, 2U, 20U);
    eol_assert_interrupted(&fixture, true);
    TEST_ASSERT_EQUAL_UINT64(eol_digest(fixture.reference), eol_digest(fixture.device));
}

/* A clean cut after an erase that completes at the endurance leaves the sector erased, as a clean
 * cut after any erase does. */
static void test_clean_cut_after_a_completed_worn_erase_leaves_the_sector_erased(void)
{
    static const uint32_t outcome[1] = {EOL_COMPLETES};
    static const uint32_t phase_after[1] = {1U};
    struct choice_driver *reference_driver = NULL;

    create_worn_pair();
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(phase_after, 1U, &reference_driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_clean_cut(fixture.reference, 2U, reference_driver));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(fixture.reference, 0U));
    choice_driver_destroy(reference_driver);
    eol_drive(&fixture, outcome, 1U);
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_clean_cut(fixture.device, 2U, eol_fault_driver(&fixture, phase_after, 1U)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(fixture.device, 0U));
    eol_assert_erase_count(&fixture, 0U, 2U);
    eol_assert_stats(&fixture, 2U, 20U);
    TEST_ASSERT_EQUAL_UINT64(eol_digest(fixture.reference), eol_digest(fixture.device));
}

/* A failed erase leaves the device powered, and a cut armed for the next operation still falls on
 * it: the read at operation 3 is cut before it runs, and the status of the last counted operation
 * stays the failure. */
static void test_cut_armed_for_a_later_operation_survives_a_failed_erase(void)
{
    static const uint32_t failing_erase[1 + 32] = {EOL_FAILS};
    static const uint32_t phase_before[1] = {0U};
    enum fsim_status status = FSIM_STATUS_OK;
    uint8_t byte = 0U;

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 0U, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_clean_cut(fixture.device, 3U,
                                                    eol_fault_driver(&fixture, phase_before, 1U)));
    eol_drive(&fixture, failing_erase, 33U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, fsim_erase_sector(fixture.device, 0U));
    eol_assert_interrupted(&fixture, false);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_read(fixture.device, 0U, &byte, 1U));
    eol_assert_stats(&fixture, 2U, 20U);
    eol_assert_interrupted(&fixture, true);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_get_last_operation_status(fixture.device, &status));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, status);
}

/* Creates a device in resolution mode at the endurance 1 and erases sector 0 once. */
static void create_resolving_device(void)
{
    eol_create(&fixture, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(fixture.device, 2U));
    eol_erase_times(&fixture, 0U, 1U);
}

/* In resolution mode a failed program completes 1 unit and defers the bits of the next one without
 * a draw, because its byte is not in a weak sector. The read of byte 1 draws its state, 1, which
 * programs the bits: byte 1 reads 0x00 and the bytes after it are unchanged. */
static void test_failed_program_in_resolution_mode_defers_the_interrupted_unit(void)
{
    static const uint32_t draws[3] = {EOL_FAILS, 1U, 1U};
    static const uint32_t bounds[3] = {2U, 4U, 3U};
    static const uint8_t expected[EOL_DEVICE_BYTES] = {0x00U, 0x00U, 0xFFU, 0xFFU,
                                                       0xFFU, 0xFFU, 0xFFU, 0xFFU};
    uint8_t bytes[EOL_DEVICE_BYTES];

    create_resolving_device();
    eol_drive(&fixture, draws, 3U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED,
                          fsim_program(fixture.device, 0U, four_zeros, 4U));
    eol_assert_draw_count(&fixture, 2U);
    eol_read_all(&fixture, bytes);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, bytes, EOL_DEVICE_BYTES);
    eol_assert_draws(&fixture, draws, bounds, 3U);
}

/* In resolution mode a failed erase resolves the deferred byte of its sector first, from the
 * device's driver: the failed program leaves byte 1 deferred, the erase resolves it as unchanged
 * (0), and then all 32 bits are unchanged (1), so the sector reads 0x00, 0xFF, 0xFF, 0xFF. */
static void test_failed_erase_in_resolution_mode_resolves_the_deferred_bytes_first(void)
{
    static const uint32_t draws[4 + 32] = {
        EOL_FAILS, 1U, EOL_FAILS, 0U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U,
        1U,        1U, 1U,        1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
    static const uint32_t bounds[4 + 32] = {2U, 4U, 2U, 3U, EOL_ERASE_BOUNDS};
    static const uint8_t expected[EOL_DEVICE_BYTES] = {0x00U, 0xFFU, 0xFFU, 0xFFU,
                                                       0xFFU, 0xFFU, 0xFFU, 0xFFU};
    uint8_t bytes[EOL_DEVICE_BYTES];

    create_resolving_device();
    eol_drive(&fixture, draws, 36U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED,
                          fsim_program(fixture.device, 0U, four_zeros, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, fsim_erase_sector(fixture.device, 0U));
    eol_assert_erase_count(&fixture, 0U, 2U);
    eol_assert_stats(&fixture, 3U, 28U);
    eol_read_all(&fixture, bytes);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, bytes, EOL_DEVICE_BYTES);
    eol_assert_draws(&fixture, draws, bounds, 36U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_torn_erase_of_a_worn_sector_makes_no_end_of_life_choice);
    RUN_TEST(test_torn_program_of_a_worn_sector_makes_no_end_of_life_choice);
    RUN_TEST(test_clean_cut_before_a_worn_erase_makes_no_end_of_life_choice);
    RUN_TEST(test_clean_cut_after_a_failed_erase_reports_the_power_cut);
    RUN_TEST(test_clean_cut_after_a_completed_worn_erase_leaves_the_sector_erased);
    RUN_TEST(test_cut_armed_for_a_later_operation_survives_a_failed_erase);
    RUN_TEST(test_failed_program_in_resolution_mode_defers_the_interrupted_unit);
    RUN_TEST(test_failed_erase_in_resolution_mode_resolves_the_deferred_bytes_first);
    return UNITY_END();
}
