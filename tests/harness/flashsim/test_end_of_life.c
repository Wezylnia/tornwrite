#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <unity.h>

#include "end_of_life_fixture.h"

/* Statuses that no test returns: NO_MEMORY and COUNTER_OVERFLOW, which the end-of-life paths share
 * with the operations whose tests (flashsim.core, flashsim.torn_ops) reach them.
 *
 * Every test uses the device of end_of_life_fixture.h. A program of one zero byte at an address
 * whose byte holds 0xFF has eight eligible transitions, so a weak sector asks for eight draws. */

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

/* Programs the byte at `address` to zero. */
static enum fsim_status program_zero(size_t address)
{
    return fsim_program(fixture.device, address, four_zeros, 1U);
}

/* Programs the four bytes from `address` to zero. */
static enum fsim_status program_four_zeros(size_t address)
{
    return fsim_program(fixture.device, address, four_zeros, 4U);
}

/* Programs the byte at `address` to zero with a driver that holds `values`. */
static enum fsim_status program_zero_with(const uint32_t *values, size_t count, size_t address)
{
    eol_drive(&fixture, values, count);
    return program_zero(address);
}

static void assert_device_bytes(const uint8_t *expected)
{
    uint8_t bytes[EOL_DEVICE_BYTES];

    eol_read_all(&fixture, bytes);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, bytes, EOL_DEVICE_BYTES);
}

/* One erase of sector 0 and a program of one byte stay below an endurance of 2, and so does the
 * second erase, which is made at the count 1. */
static void test_operations_below_the_endurance_need_no_driver(void)
{
    eol_create(&fixture, 2U);
    eol_erase_times(&fixture, 0U, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_zero(0U));
    eol_erase_times(&fixture, 0U, 1U);
    eol_assert_erase_count(&fixture, 0U, 2U);
    eol_assert_stats(&fixture, 3U, 22U);
}

/* A program across both sectors with no erase of either stays below an endurance of 1. */
static void test_program_across_two_sectors_below_the_endurance_needs_no_driver(void)
{
    static const uint8_t expected[EOL_DEVICE_BYTES] = {0xFFU, 0xFFU, 0x00U, 0x00U,
                                                       0x00U, 0x00U, 0xFFU, 0xFFU};

    eol_create(&fixture, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_four_zeros(2U));
    eol_assert_stats(&fixture, 1U, 8U);
    assert_device_bytes(expected);
}

/* With the count 2 at the endurance 2, the erase asks for a choice. Without a driver it returns
 * the choice status and changes nothing, and the other sector, at the count 0, is still erased. */
static void test_erase_at_the_endurance_without_a_driver_changes_nothing(void)
{
    uint64_t before = 0U;

    eol_create(&fixture, 2U);
    eol_erase_times(&fixture, 0U, 2U);
    before = eol_digest(fixture.device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_erase_sector(fixture.device, 0U));
    TEST_ASSERT_EQUAL_UINT64(before, eol_digest(fixture.device));
    eol_assert_erase_count(&fixture, 0U, 2U);
    eol_assert_stats(&fixture, 2U, 20U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(fixture.device, 1U));
    eol_assert_erase_count(&fixture, 1U, 1U);
    eol_assert_stats(&fixture, 3U, 30U);
}

/* With the count 1 at the endurance 1, the program asks for a choice. Without a driver it returns
 * the choice status and changes nothing. A program of the other sector and a read of the worn
 * sector need no choice. */
static void test_program_at_the_endurance_without_a_driver_changes_nothing(void)
{
    uint8_t byte = 0x00U;
    uint64_t before = 0U;

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 0U, 1U);
    before = eol_digest(fixture.device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, program_zero(1U));
    TEST_ASSERT_EQUAL_UINT64(before, eol_digest(fixture.device));
    eol_assert_stats(&fixture, 1U, 10U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_zero(4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(fixture.device, 1U, &byte, 1U));
    TEST_ASSERT_EQUAL_UINT8(0xFFU, byte);
    eol_assert_stats(&fixture, 3U, 13U);
}

/* An endurance of 0 is no limit: twenty erases of one sector and a program need no driver. */
static void test_a_profile_without_an_endurance_never_asks_for_a_choice(void)
{
    eol_create(&fixture, 0U);
    eol_erase_times(&fixture, 0U, 20U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_zero(0U));
    eol_assert_erase_count(&fixture, 0U, 20U);
    eol_assert_stats(&fixture, 21U, 202U);
}

/* The outcome 0 completes an erase at the endurance: the sector is erased, the count and the clock
 * grow, and the one draw has the bound 2. */
static void test_erase_that_the_driver_completes_erases_the_sector(void)
{
    static const uint32_t outcome[1] = {EOL_COMPLETES};
    static const uint32_t bounds[1] = {2U};
    static const uint8_t expected[EOL_DEVICE_BYTES] = {0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                                       0xFFU, 0xFFU, 0xFFU, 0xFFU};

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 0U, 1U);
    eol_drive(&fixture, outcome, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_four_zeros(0U));
    eol_drive(&fixture, outcome, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(fixture.device, 0U));
    eol_assert_draws(&fixture, outcome, bounds, 1U);
    eol_assert_erase_count(&fixture, 0U, 2U);
    eol_assert_stats(&fixture, 3U, 28U);
    assert_device_bytes(expected);
}

/* The outcome 0 completes a program at the endurance: byte 1 becomes 0xA5 and nothing else changes,
 * and the one draw has the bound 2. */
static void test_program_that_the_driver_completes_programs_the_bytes(void)
{
    static const uint32_t outcome[1] = {EOL_COMPLETES};
    static const uint32_t bounds[1] = {2U};
    static const uint8_t pattern = 0xA5U;
    static const uint8_t expected[EOL_DEVICE_BYTES] = {0xFFU, 0xA5U, 0xFFU, 0xFFU,
                                                       0xFFU, 0xFFU, 0xFFU, 0xFFU};

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 0U, 1U);
    eol_drive(&fixture, outcome, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(fixture.device, 1U, &pattern, 1U));
    eol_assert_draws(&fixture, outcome, bounds, 1U);
    eol_assert_stats(&fixture, 2U, 12U);
    assert_device_bytes(expected);
}

/* A failed erase marks the sector weak, and a later erase that completes clears the marker: the
 * program after it draws only its end-of-life outcome, as a program of a sector that is not weak.
 */
static void test_erase_that_completes_after_a_failure_clears_the_weak_marker(void)
{
    static const uint32_t failing_erase[1 + 32] = {EOL_FAILS};
    static const uint32_t outcome[1] = {EOL_COMPLETES};
    static const uint32_t bounds[1] = {2U};
    static const uint8_t expected[EOL_DEVICE_BYTES] = {0x00U, 0xFFU, 0xFFU, 0xFFU,
                                                       0xFFU, 0xFFU, 0xFFU, 0xFFU};

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 0U, 1U);
    eol_drive(&fixture, failing_erase, 33U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, fsim_erase_sector(fixture.device, 0U));
    eol_drive(&fixture, outcome, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(fixture.device, 0U));
    eol_drive(&fixture, outcome, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_zero(0U));
    eol_assert_draws(&fixture, outcome, bounds, 1U);
    eol_assert_erase_count(&fixture, 0U, 3U);
    assert_device_bytes(expected);
}

/* The outcome 1 fails an erase of the sector 0 whose four bytes hold 0x00. The failure applies the
 * states of EOL_ERASE_STATES, as a torn erase does:
 * - byte 0 is erased: 0xFF;
 * - byte 1 is unchanged: 0x00;
 * - byte 2 has bits 0, 2, 4 and 6 erased: 0x55;
 * - byte 3 has bit 0 unstable and bits 1 to 7 erased: 0xFE, and the read draws 1 for bit 0: 0xFF.
 * The device stays powered, counts the erase and charges its time: 10 ns for the first erase, 8 for
 * the program of four bytes, and 10 for the failed erase. */
static void test_erase_that_fails_leaves_the_partial_states_and_reports_the_failure(void)
{
    static const uint32_t program_outcome[1] = {EOL_COMPLETES};
    static const uint32_t failing_erase[1 + 32 + 1] = {EOL_FAILS, EOL_ERASE_STATES, 1U};
    static const uint32_t bounds[1 + 32 + 1] = {2U, EOL_ERASE_BOUNDS, 2U};
    static const uint8_t expected[EOL_DEVICE_BYTES] = {0xFFU, 0x00U, 0x55U, 0xFFU,
                                                       0xFFU, 0xFFU, 0xFFU, 0xFFU};

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 0U, 1U);
    eol_drive(&fixture, program_outcome, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_four_zeros(0U));
    eol_drive(&fixture, failing_erase, 34U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, fsim_erase_sector(fixture.device, 0U));
    eol_assert_stats(&fixture, 3U, 28U);
    eol_assert_erase_count(&fixture, 0U, 2U);
    eol_assert_interrupted(&fixture, false);
    assert_device_bytes(expected);
    eol_assert_draws(&fixture, failing_erase, bounds, 34U);
}

/* The state that a failed erase leaves, the weak marker included, equals the state of a torn erase
 * that draws the same 32 states, once the torn device is reopened. */
static void test_failed_erase_leaves_the_state_of_a_torn_erase_with_the_same_states(void)
{
    static const uint32_t program_outcome[1] = {EOL_COMPLETES};
    static const uint32_t failing_erase[1 + 32] = {EOL_FAILS, EOL_ERASE_STATES};
    static const uint32_t torn_states[32] = {EOL_ERASE_STATES};

    eol_create(&fixture, 1U);
    eol_create_reference(&fixture);
    eol_erase_times(&fixture, 0U, 1U);
    eol_drive(&fixture, program_outcome, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_four_zeros(0U));
    eol_drive(&fixture, failing_erase, 33U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, fsim_erase_sector(fixture.device, 0U));

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(fixture.reference, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(fixture.reference, 0U, four_zeros, 4U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(fixture.reference, 3U, 0U,
                                                     eol_fault_driver(&fixture, torn_states, 32U)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(fixture.reference, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(fixture.reference));
    TEST_ASSERT_EQUAL_UINT64(eol_digest(fixture.reference), eol_digest(fixture.device));
}

/* Fails the program of four zero bytes at address 0 of a device at the endurance 1 whose sector 0
 * has been erased once. The failure has completed 2 units, so bytes 0 and 1 are programmed, byte 2
 * is the interrupted unit with the states of EOL_PROGRAM_STATES, and byte 3 is unchanged. The
 * driver also holds the values 0 and 1 that a read of byte 2 draws for its unstable bits 4 and 5.
 */
static void fail_program_after_two_completed_bytes(void)
{
    static const uint32_t failing_program[1 + 1 + 8 + 2] = {EOL_FAILS, 2U, EOL_PROGRAM_STATES, 0U,
                                                            1U};

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 0U, 1U);
    eol_drive(&fixture, failing_program, 12U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, program_four_zeros(0U));
}

/* The failed program draws the outcome (bound 2), the number of completed units (bound 4), and
 * the eight states of the interrupted byte. The time of the whole request of 8 ns is charged and
 * the erase count does not change. The read then draws 0 for the unstable bit 4 and 1 for bit 5 of
 * byte 2, which holds 0x7A, so it reads 0x6A. */
static void test_program_that_fails_leaves_the_prefix_and_a_partial_unit(void)
{
    static const uint32_t draws[12] = {EOL_FAILS, 2U, EOL_PROGRAM_STATES, 0U, 1U};
    static const uint32_t bounds[12] = {2U, 4U, EOL_PROGRAM_BOUNDS, 2U, 2U};
    static const uint8_t expected[EOL_DEVICE_BYTES] = {0x00U, 0x00U, 0x6AU, 0xFFU,
                                                       0xFFU, 0xFFU, 0xFFU, 0xFFU};
    uint8_t bytes[EOL_DEVICE_BYTES];

    fail_program_after_two_completed_bytes();
    eol_assert_stats(&fixture, 2U, 18U);
    eol_assert_erase_count(&fixture, 0U, 1U);
    eol_assert_interrupted(&fixture, false);
    eol_assert_draw_count(&fixture, 10U);
    eol_read_all(&fixture, bytes);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, bytes, EOL_DEVICE_BYTES);
    eol_assert_draws(&fixture, draws, bounds, 12U);
}

/* A failed program marks the sector weak: the next program of the sector draws its outcome and one
 * state for each of the eight bits of a byte that holds 0xFF. */
static void test_program_that_fails_marks_the_sector_weak(void)
{
    static const uint32_t draws[9] = {EOL_COMPLETES, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
    static const uint32_t bounds[9] = {2U, EOL_PROGRAM_BOUNDS};
    uint8_t byte = 0xFFU;

    fail_program_after_two_completed_bytes();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_zero_with(draws, 9U, 3U));
    eol_assert_draws(&fixture, draws, bounds, 9U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(fixture.device, 3U, &byte, 1U));
    TEST_ASSERT_EQUAL_UINT8(0x00U, byte);
}

/* A program that crosses the sectors makes one choice when only its second sector is worn. */
static void test_program_across_two_sectors_asks_once_when_the_second_is_worn(void)
{
    static const uint32_t outcome[1] = {EOL_COMPLETES};
    static const uint32_t bounds[1] = {2U};
    static const uint8_t expected[EOL_DEVICE_BYTES] = {0xFFU, 0xFFU, 0x00U, 0x00U,
                                                       0x00U, 0x00U, 0xFFU, 0xFFU};

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 1U, 1U);
    eol_drive(&fixture, outcome, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_four_zeros(2U));
    eol_assert_draws(&fixture, outcome, bounds, 1U);
    eol_assert_stats(&fixture, 2U, 18U);
    assert_device_bytes(expected);
}

/* A program that ends at the last byte of sector 0 does not touch sector 1, whose wear it ignores.
 */
static void test_program_ending_at_the_end_of_a_sector_ignores_the_next_sector(void)
{
    static const uint8_t expected[EOL_DEVICE_BYTES] = {0x00U, 0x00U, 0x00U, 0x00U,
                                                       0xFFU, 0xFFU, 0xFFU, 0xFFU};

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 1U, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_four_zeros(0U));
    eol_assert_stats(&fixture, 2U, 18U);
    assert_device_bytes(expected);
}

/* A program that starts at the first byte of sector 1 does not touch sector 0, whose wear it
 * ignores. */
static void test_program_starting_at_the_start_of_a_sector_ignores_the_previous_sector(void)
{
    static const uint8_t expected[EOL_DEVICE_BYTES] = {0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                                       0x00U, 0x00U, 0x00U, 0x00U};

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 0U, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_four_zeros(4U));
    eol_assert_stats(&fixture, 2U, 18U);
    assert_device_bytes(expected);
}

/* A program that crosses the sectors makes one choice, not two, when both are worn. */
static void test_program_across_two_sectors_asks_once_when_both_are_worn(void)
{
    static const uint32_t outcome[1] = {EOL_COMPLETES};
    static const uint32_t bounds[1] = {2U};

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 0U, 1U);
    eol_erase_times(&fixture, 1U, 1U);
    eol_drive(&fixture, outcome, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_four_zeros(2U));
    eol_assert_draws(&fixture, outcome, bounds, 1U);
    eol_assert_stats(&fixture, 3U, 28U);
}

/* Fails the program of four zero bytes at address 2, across both sectors, with `completed` units
 * completed and the eight states of an interrupted byte that leave it unchanged. */
static void fail_program_across_the_sectors(uint32_t completed)
{
    const uint32_t failing_program[10] = {EOL_FAILS, completed, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};

    eol_drive(&fixture, failing_program, 10U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, program_four_zeros(2U));
}

/* Only sector 1 is worn. The failure marks it, and only it, weak: sector 0 takes a program with an
 * empty driver, and sector 1 asks for the draws of the eight bits and finds none. */
static void test_failed_program_across_two_sectors_marks_only_a_worn_second_sector(void)
{
    static const uint32_t none[1] = {0U};
    static const uint32_t outcome[1] = {EOL_COMPLETES};
    static const uint8_t expected[EOL_DEVICE_BYTES] = {0xFFU, 0xFFU, 0x00U, 0x00U,
                                                       0x00U, 0xFFU, 0xFFU, 0xFFU};

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 1U, 1U);
    fail_program_across_the_sectors(3U);
    assert_device_bytes(expected);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_zero_with(none, 0U, 0U));
    eol_assert_draw_count(&fixture, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, program_zero_with(outcome, 1U, 6U));
}

/* Only sector 0 is worn. The failure marks it, and only it, weak. */
static void test_failed_program_across_two_sectors_marks_only_a_worn_first_sector(void)
{
    static const uint32_t none[1] = {0U};
    static const uint32_t outcome[1] = {EOL_COMPLETES};
    static const uint8_t expected[EOL_DEVICE_BYTES] = {0xFFU, 0xFFU, 0x00U, 0xFFU,
                                                       0xFFU, 0xFFU, 0xFFU, 0xFFU};

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 0U, 1U);
    fail_program_across_the_sectors(1U);
    assert_device_bytes(expected);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_zero_with(none, 0U, 4U));
    eol_assert_draw_count(&fixture, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, program_zero_with(outcome, 1U, 0U));
}

/* Both sectors are worn, and the failure marks both weak. */
static void test_failed_program_across_two_sectors_marks_both_worn_sectors(void)
{
    static const uint32_t outcome[1] = {EOL_COMPLETES};

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 0U, 1U);
    eol_erase_times(&fixture, 1U, 1U);
    fail_program_across_the_sectors(3U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, program_zero_with(outcome, 1U, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, program_zero_with(outcome, 1U, 6U));
}

/* A failed erase whose driver runs out after the outcome changes nothing: the state, the clock,
 * the erase count and the powered state are those before, and the next erase can complete. */
static void test_erase_that_runs_out_of_draws_while_failing_changes_nothing(void)
{
    static const uint32_t short_failure[4] = {EOL_FAILS, 0U, 0U, 0U};
    static const uint32_t outcome[1] = {EOL_COMPLETES};
    uint64_t before = 0U;

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 0U, 1U);
    before = eol_digest(fixture.device);
    eol_drive(&fixture, short_failure, 4U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_erase_sector(fixture.device, 0U));
    TEST_ASSERT_EQUAL_UINT64(before, eol_digest(fixture.device));
    eol_assert_erase_count(&fixture, 0U, 1U);
    eol_assert_stats(&fixture, 1U, 10U);
    eol_assert_interrupted(&fixture, false);
    eol_drive(&fixture, outcome, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(fixture.device, 0U));
    eol_assert_stats(&fixture, 2U, 20U);
}

/* A failed program whose driver runs out after the outcome, or inside the interrupted byte,
 * changes nothing. */
static void test_program_that_runs_out_of_draws_while_failing_changes_nothing(void)
{
    static const uint32_t only_outcome[1] = {EOL_FAILS};
    static const uint32_t inside_byte[5] = {EOL_FAILS, 2U, 1U, 1U, 1U};
    uint64_t before = 0U;

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 0U, 1U);
    before = eol_digest(fixture.device);
    eol_drive(&fixture, only_outcome, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, program_four_zeros(0U));
    TEST_ASSERT_EQUAL_UINT64(before, eol_digest(fixture.device));
    eol_drive(&fixture, inside_byte, 5U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, program_four_zeros(0U));
    TEST_ASSERT_EQUAL_UINT64(before, eol_digest(fixture.device));
    eol_assert_stats(&fixture, 1U, 10U);
    eol_assert_interrupted(&fixture, false);
}

/* The outcome has the bound 2, so a driver that holds 2 is refused for both operations, and the
 * device does not change. */
static void test_outcome_beyond_the_bound_changes_nothing(void)
{
    static const uint32_t beyond[1] = {2U};
    uint64_t before = 0U;

    eol_create(&fixture, 1U);
    eol_erase_times(&fixture, 0U, 1U);
    before = eol_digest(fixture.device);
    eol_drive(&fixture, beyond, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_erase_sector(fixture.device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, program_zero_with(beyond, 1U, 0U));
    TEST_ASSERT_EQUAL_UINT64(before, eol_digest(fixture.device));
    eol_assert_stats(&fixture, 1U, 10U);
}

/* The last operation status is OK before any operation. A failed program reports the failure, a
 * refused program leaves it, a read reports OK, and an erase that a clean cut follows reports the
 * power cut. Invalid arguments leave the output unchanged. */
static void test_last_operation_status_follows_the_last_counted_operation(void)
{
    static const uint32_t failing_program[1 + 1 + 8] = {EOL_FAILS};
    static const uint32_t phase_after[1] = {1U};
    enum fsim_status status = FSIM_STATUS_IO_ERROR;
    uint8_t byte = 0U;

    eol_create(&fixture, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_get_last_operation_status(NULL, &status));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_get_last_operation_status(fixture.device, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_IO_ERROR, status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_get_last_operation_status(fixture.device, &status));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, status);
    eol_erase_times(&fixture, 0U, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED,
                          program_zero_with(failing_program, 10U, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_get_last_operation_status(fixture.device, &status));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, program_zero(8U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_get_last_operation_status(fixture.device, &status));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(fixture.device, 3U, &byte, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_get_last_operation_status(fixture.device, &status));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, status);
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_clean_cut(fixture.device, 4U, eol_fault_driver(&fixture, phase_after, 1U)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(fixture.device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_get_last_operation_status(fixture.device, &status));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, status);
}

/* Creates a device with no endurance and arms a clean cut after its first operation. */
static void create_device_cut_after_its_first_operation(void)
{
    static const uint32_t phase_after[1] = {1U};

    eol_release(&fixture);
    fixture = (struct end_of_life_fixture){0};
    eol_create(&fixture, 0U);
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_clean_cut(fixture.device, 1U, eol_fault_driver(&fixture, phase_after, 1U)));
}

static void assert_last_status_is_the_power_cut(void)
{
    enum fsim_status status = FSIM_STATUS_OK;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_get_last_operation_status(fixture.device, &status));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, status);
}

/* A read, a program and an erase that a clean cut follows, and a torn program and a torn erase,
 * each report the power cut. The torn faults draw states of 0 only. */
static void test_last_operation_status_reports_the_power_cut_of_each_kind_of_operation(void)
{
    static const uint32_t torn_program_states[1 + 8] = {0U};
    static const uint32_t torn_erase_states[32] = {0U};
    uint8_t byte = 0U;

    create_device_cut_after_its_first_operation();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_read(fixture.device, 0U, &byte, 1U));
    assert_last_status_is_the_power_cut();
    create_device_cut_after_its_first_operation();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, program_zero(0U));
    assert_last_status_is_the_power_cut();
    create_device_cut_after_its_first_operation();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(fixture.device, 0U));
    assert_last_status_is_the_power_cut();
    eol_release(&fixture);
    fixture = (struct end_of_life_fixture){0};
    eol_create(&fixture, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              fixture.device, 1U,
                                              eol_fault_driver(&fixture, torn_program_states, 9U)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, program_zero(0U));
    assert_last_status_is_the_power_cut();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(fixture.device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_erase(
                                              fixture.device, 2U, 1U,
                                              eol_fault_driver(&fixture, torn_erase_states, 32U)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(fixture.device, 1U));
    assert_last_status_is_the_power_cut();
}

/* The statuses that an observer reads inside its call. */
struct observed_statuses {
    const struct fsim_device *device;
    enum fsim_status statuses[3];
    size_t count;
};

static void record_status(void *context, uint64_t operation_index,
                          enum fsim_trace_operation operation, uint64_t address_bytes,
                          uint64_t length_bytes)
{
    struct observed_statuses *observed = context;

    (void)operation_index;
    (void)operation;
    (void)address_bytes;
    (void)length_bytes;
    if (observed->count < 3U &&
        fsim_device_get_last_operation_status(
            observed->device, &observed->statuses[observed->count]) == FSIM_STATUS_OK) {
        ++observed->count;
    }
}

/* An observer reads the status of the operation that it is told about: an erase that completes, a
 * failed erase, and a read. */
static void test_observer_reads_the_status_of_the_operation_it_is_told_about(void)
{
    static const uint32_t failing_erase[1 + 32] = {EOL_FAILS};
    struct observed_statuses observed = {
        .device = NULL,
        .statuses = {FSIM_STATUS_IO_ERROR, FSIM_STATUS_IO_ERROR, FSIM_STATUS_IO_ERROR},
        .count = 0U};
    uint8_t byte = 0U;

    eol_create(&fixture, 1U);
    observed.device = fixture.device;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              fixture.device, record_status, &observed));
    eol_erase_times(&fixture, 0U, 1U);
    eol_drive(&fixture, failing_erase, 33U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, fsim_erase_sector(fixture.device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(fixture.device, 3U, &byte, 1U));
    TEST_ASSERT_EQUAL_UINT64(3U, observed.count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, observed.statuses[0]);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, observed.statuses[1]);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, observed.statuses[2]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_operations_below_the_endurance_need_no_driver);
    RUN_TEST(test_program_across_two_sectors_below_the_endurance_needs_no_driver);
    RUN_TEST(test_erase_at_the_endurance_without_a_driver_changes_nothing);
    RUN_TEST(test_program_at_the_endurance_without_a_driver_changes_nothing);
    RUN_TEST(test_a_profile_without_an_endurance_never_asks_for_a_choice);
    RUN_TEST(test_erase_that_the_driver_completes_erases_the_sector);
    RUN_TEST(test_program_that_the_driver_completes_programs_the_bytes);
    RUN_TEST(test_erase_that_completes_after_a_failure_clears_the_weak_marker);
    RUN_TEST(test_erase_that_fails_leaves_the_partial_states_and_reports_the_failure);
    RUN_TEST(test_failed_erase_leaves_the_state_of_a_torn_erase_with_the_same_states);
    RUN_TEST(test_program_that_fails_leaves_the_prefix_and_a_partial_unit);
    RUN_TEST(test_program_that_fails_marks_the_sector_weak);
    RUN_TEST(test_program_across_two_sectors_asks_once_when_the_second_is_worn);
    RUN_TEST(test_program_ending_at_the_end_of_a_sector_ignores_the_next_sector);
    RUN_TEST(test_program_starting_at_the_start_of_a_sector_ignores_the_previous_sector);
    RUN_TEST(test_program_across_two_sectors_asks_once_when_both_are_worn);
    RUN_TEST(test_failed_program_across_two_sectors_marks_only_a_worn_second_sector);
    RUN_TEST(test_failed_program_across_two_sectors_marks_only_a_worn_first_sector);
    RUN_TEST(test_failed_program_across_two_sectors_marks_both_worn_sectors);
    RUN_TEST(test_erase_that_runs_out_of_draws_while_failing_changes_nothing);
    RUN_TEST(test_program_that_runs_out_of_draws_while_failing_changes_nothing);
    RUN_TEST(test_outcome_beyond_the_bound_changes_nothing);
    RUN_TEST(test_last_operation_status_follows_the_last_counted_operation);
    RUN_TEST(test_last_operation_status_reports_the_power_cut_of_each_kind_of_operation);
    RUN_TEST(test_observer_reads_the_status_of_the_operation_it_is_told_about);
    return UNITY_END();
}
