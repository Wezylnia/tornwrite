#include <stdbool.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "unity.h"

/* The torn erase by phase of a profile with a pre-program step, and the failed erase of a worn
 * sector with that profile. A torn erase draws its phase first. The pre-program and erase phases
 * then draw one state per bit, least-significant bit first in increasing byte order, and the
 * recovery phase draws none.
 *
 * Statuses of the erase that no test returns: NO_MEMORY, which only a failed allocation of the
 * planning buffers returns. No test fails an allocation. */

static const struct fsim_geometry one_byte_geometry = {1U, 1U, 1U, 1U};
static const struct fsim_geometry two_byte_geometry = {2U, 1U, 1U, 1U};
static const uint8_t initial_bytes[2] = {0xA5U, 0x3CU};

void setUp(void)
{
}

void tearDown(void)
{
}

static struct choice_driver *create_replay(const uint32_t *values, size_t value_count)
{
    struct choice_driver *driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(values, value_count, &driver));
    return driver;
}

/* Creates a device of the pre-programming profile and programs its bytes from `bytes`, one program
 * of the whole sector at address 0. */
static struct fsim_device *create_programmed_device(const struct fsim_geometry *geometry,
                                                    const uint8_t *bytes)
{
    struct fsim_device *device = NULL;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(geometry, &fsim_profile_pre_programming_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_program(device, 0U, bytes, geometry->sector_size_bytes));
    return device;
}

/* Arms a torn erase of sector 0 at the next operation, runs it, and reopens the device. The
 * torn erase returns the power cut. */
static void run_torn_erase(struct fsim_device *device, struct choice_driver *choices)
{
    struct fsim_stats stats = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_erase(
                                              device, stats.operation_count + 1U, 0U, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
}

/* Asserts the draws that `driver` recorded: each value with its upper bound, in order. */
static void assert_draws(const struct choice_driver *driver, const uint32_t *values,
                         const uint32_t *bounds, size_t count)
{
    const uint32_t *recorded_values = NULL;
    const uint32_t *recorded_bounds = NULL;
    size_t recorded_count = 0U;
    size_t bound_count = 0U;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(driver, &recorded_values, &recorded_count));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_bounds(driver, &recorded_bounds, &bound_count));
    TEST_ASSERT_EQUAL_UINT64((uint64_t)count, (uint64_t)recorded_count);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)count, (uint64_t)bound_count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(values, recorded_values, count);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(bounds, recorded_bounds, count);
}

/* Asserts the stored bits and the unstable mask of the byte at `address_bytes`, with no deferred
 * bits and no last read value. */
static void assert_byte_state(const struct fsim_device *device, size_t address_bytes,
                              uint8_t stored_value, uint8_t unstable_mask)
{
    struct fsim_byte_state state = {0U, 0U, 0U, FSIM_LAST_READ_NONE};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_get_byte_state(device, address_bytes, &state));
    TEST_ASSERT_EQUAL_UINT8(stored_value, state.stored_value);
    TEST_ASSERT_EQUAL_UINT8(unstable_mask, state.unstable_mask);
    TEST_ASSERT_EQUAL_UINT8(0U, state.deferred_mask);
    TEST_ASSERT_EQUAL_INT(FSIM_LAST_READ_NONE, state.last_read);
}

/* A sector that is weak refuses a program of zeroes over its 1 bits when no driver is attached. The
 * sector of each test below holds a 1 bit, so the refusal shows the weak marker. */
static void assert_sector_is_weak(struct fsim_device *device)
{
    const uint8_t zero = 0x00U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_program(device, 0U, &zero, 1U));
}

/* Phase 0 keeps or programs each bit of 0xA5 (1010 0101). The draws for bits 0 to 7 are 1, 0, 1, 1,
 * 0, 0, 1, 0. Bits 0 and 2 change from 1 to 0, bits 3 and 6 are programmed although they hold 0,
 * bits 1 and 4 keep 0, and bits 5 and 7 keep 1. The byte holds 0xA0 (1010 0000). */
static void test_pre_program_phase_keeps_or_programs_each_bit(void)
{
    const uint32_t states[9] = {0U, 1U, 0U, 1U, 1U, 0U, 0U, 1U, 0U};
    const uint32_t bounds[9] = {3U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U};
    struct choice_driver *choices = create_replay(states, 9U);
    struct fsim_device *device = create_programmed_device(&one_byte_geometry, initial_bytes);

    run_torn_erase(device, choices);

    assert_draws(choices, states, bounds, 9U);
    assert_byte_state(device, 0U, 0xA0U, 0x00U);
    choice_driver_destroy(choices);
    fsim_device_destroy(device);
}

/* A first torn erase in phase 1 leaves bit 0 unstable and stored at 0, and bits 1 to 7 at 1: the
 * byte stores 0xFE with the unstable mask 0x01. A second torn erase in phase 0 programs bit 0 and
 * keeps the others. A program does not settle an unstable bit, so the byte keeps 0xFE and the mask
 * 0x01. */
static void test_pre_program_phase_keeps_an_unstable_bit_unstable(void)
{
    const uint32_t first_states[9] = {1U, 2U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
    const uint32_t second_states[9] = {0U, 1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    const uint32_t second_bounds[9] = {3U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U};
    struct choice_driver *first_choices = create_replay(first_states, 9U);
    struct choice_driver *second_choices = create_replay(second_states, 9U);
    struct fsim_device *device = create_programmed_device(&one_byte_geometry, initial_bytes);

    run_torn_erase(device, first_choices);
    assert_byte_state(device, 0U, 0xFEU, 0x01U);
    run_torn_erase(device, second_choices);

    assert_draws(second_choices, second_states, second_bounds, 9U);
    assert_byte_state(device, 0U, 0xFEU, 0x01U);
    choice_driver_destroy(second_choices);
    choice_driver_destroy(first_choices);
    fsim_device_destroy(device);
}

/* Phase 1 starts every bit at 0, as the pre-program has cleared it. The draws are 2, 1, 0, 1, 2, 0,
 * 1, 2 for bits 0 to 7: bits 0, 4 and 7 are unstable and stored at 0, bits 1, 3 and 6 read 1, and
 * bits 2 and 5 read 0. The byte stores 0x4A (0100 1010), and the unstable mask is 0x91 (1001 0001).
 */
static void test_erase_phase_reads_zero_one_or_unstable_per_bit(void)
{
    const uint32_t states[9] = {1U, 2U, 1U, 0U, 1U, 2U, 0U, 1U, 2U};
    const uint32_t bounds[9] = {3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U, 3U};
    struct choice_driver *choices = create_replay(states, 9U);
    struct fsim_device *device = create_programmed_device(&one_byte_geometry, initial_bytes);

    run_torn_erase(device, choices);

    assert_draws(choices, states, bounds, 9U);
    assert_byte_state(device, 0U, 0x4AU, 0x91U);
    assert_sector_is_weak(device);
    choice_driver_destroy(choices);
    fsim_device_destroy(device);
}

/* The recovery phase leaves every bit at 1 and draws no bit state. The recorded draws hold the
 * phase alone, so a per-bit draw would exhaust the sequence and return CHOICE_ERROR. */
static void test_recovery_phase_sets_every_bit_one_without_a_draw(void)
{
    const uint32_t states[1] = {2U};
    const uint32_t bounds[1] = {3U};
    struct choice_driver *choices = create_replay(states, 1U);
    struct fsim_device *device = create_programmed_device(&one_byte_geometry, initial_bytes);

    run_torn_erase(device, choices);

    assert_draws(choices, states, bounds, 1U);
    assert_byte_state(device, 0U, 0xFFU, 0x00U);
    assert_sector_is_weak(device);
    choice_driver_destroy(choices);
    fsim_device_destroy(device);
}

/* The phase and three bit draws are given, and the fourth bit has no draw. The torn erase returns
 * CHOICE_ERROR and changes nothing: the sector keeps 0xA5, its erase count stays 0, the device is
 * not interrupted, and the sector is not weak, so a program of zeroes succeeds. */
static void test_pre_program_erase_choice_exhaustion_preserves_flash(void)
{
    const uint32_t states[4] = {0U, 1U, 0U, 1U};
    const uint32_t bounds[4] = {3U, 2U, 2U, 2U};
    const uint8_t zero = 0x00U;
    uint64_t erase_count = UINT64_MAX;
    bool interrupted = true;
    struct choice_driver *choices = create_replay(states, 4U);
    struct fsim_device *device = create_programmed_device(&one_byte_geometry, initial_bytes);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_erase(device, 2U, 0U, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_erase_sector(device, 0U));

    assert_draws(choices, states, bounds, 4U);
    assert_byte_state(device, 0U, 0xA5U, 0x00U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(device, 0U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(0U, erase_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(device, &interrupted));
    TEST_ASSERT_FALSE(interrupted);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, &zero, 1U));
    choice_driver_destroy(choices);
    fsim_device_destroy(device);
}

/* The pre-program phase applies the bits byte by byte, so byte 0 takes the first eight draws and
 * byte 1 the next eight. Byte 0 (0xA5) takes 1, 0, 1, 0, 1, 0, 1, 0: bits 0 and 2 change from 1 to
 * 0, and bits 4 and 6 are programmed although they hold 0, which leaves 0xA0. Byte 1 (0x3C) takes
 * 0, 1, 0, 1, 0, 1, 0, 1: of the programmed bits 1, 3, 5 and 7, only bits 3 and 5 hold 1 in 0x3C,
 * so they change to 0 and 0x14 (0001 0100) remains. A bit-by-bit order would give other bytes. */
static void test_pre_program_erase_applies_bits_in_byte_order(void)
{
    const uint32_t states[17] = {0U, 1U, 0U, 1U, 0U, 1U, 0U, 1U, 0U,
                                 0U, 1U, 0U, 1U, 0U, 1U, 0U, 1U};
    const uint32_t bounds[17] = {3U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U,
                                 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U};
    struct choice_driver *choices = create_replay(states, 17U);
    struct fsim_device *device = create_programmed_device(&two_byte_geometry, initial_bytes);

    run_torn_erase(device, choices);

    assert_draws(choices, states, bounds, 17U);
    assert_byte_state(device, 0U, 0xA0U, 0x00U);
    assert_byte_state(device, 1U, 0x14U, 0x00U);
    choice_driver_destroy(choices);
    fsim_device_destroy(device);
}

/* In resolution at first access, the deferred byte of the sector resolves before the phase. The
 * byte holds 0xFF, and the draw of its deferred state is 0, unchanged, so it stays 0xFF. The
 * pre-program draws are 1, 0, 0, 0, 0, 0, 0, 0: bit 0 is programmed, the others keep 1, which
 * leaves 0xFE. If the resolution were skipped, the deferred bits would remain, and the read without
 * a driver would return CHOICE_ERROR. */
static void test_pre_program_erase_resolves_deferred_bytes_before_its_phase(void)
{
    const uint32_t state_values[1] = {0U};
    const uint32_t state_bounds[1] = {3U};
    const uint32_t erase_values[9] = {0U, 1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    const uint32_t erase_bounds[9] = {3U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U};
    const uint32_t completed_units[1] = {0U};
    const uint8_t request[1] = {0x00U};
    uint8_t actual = 0U;
    struct choice_driver *state_choices = create_replay(state_values, 1U);
    struct choice_driver *torn_program_choices = create_replay(completed_units, 1U);
    struct choice_driver *erase_choices = create_replay(erase_values, 9U);
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_create(&one_byte_geometry, &fsim_profile_pre_programming_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_program(device, 1U, torn_program_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 0U, request, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, state_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_torn_erase(device, 2U, 0U, erase_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, &actual, 1U));
    TEST_ASSERT_EQUAL_UINT8(0xFEU, actual);
    assert_draws(state_choices, state_values, state_bounds, 1U);
    assert_draws(erase_choices, erase_values, erase_bounds, 9U);
    choice_driver_destroy(torn_program_choices);
    choice_driver_destroy(erase_choices);
    choice_driver_destroy(state_choices);
    fsim_device_destroy(device);
}

/* A worn sector fails its erase. The first erase makes the sector worn, since its endurance is 1.
 * The second erase draws the end-of-life outcome 1, which fails it, then the phase 0, then the
 * eight pre-program draws 1, 0, 1, 1, 0, 0, 1, 0. The sector holds 0xFF before, so bits 0, 2, 3 and
 * 6 are programmed and the byte holds 0xB2 (1011 0010). The failed erase counts as an erase, so the
 * count is 2. */
static void test_failed_erase_of_worn_sector_applies_the_pre_program_phase(void)
{
    const uint32_t states[10] = {1U, 0U, 1U, 0U, 1U, 1U, 0U, 0U, 1U, 0U};
    const uint32_t bounds[10] = {2U, 3U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U};
    struct fsim_profile profile = fsim_profile_pre_programming_nor;
    struct choice_driver *choices = create_replay(states, 10U);
    struct fsim_device *device = NULL;
    uint64_t erase_count = 0U;

    profile.endurance_erases = 1U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&one_byte_geometry, &profile, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, fsim_erase_sector(device, 0U));

    assert_draws(choices, states, bounds, 10U);
    assert_byte_state(device, 0U, 0xB2U, 0x00U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(device, 0U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(2U, erase_count);
    choice_driver_destroy(choices);
    fsim_device_destroy(device);
}

/* Phase 0 leaves the sector not weak. The draws of the keeps-or-programs test leave 0xA0, and with
 * no driver attached a program of zeroes succeeds, so the byte reads 0x00. */
static void test_pre_program_phase_leaves_the_sector_not_weak(void)
{
    const uint32_t states[9] = {0U, 1U, 0U, 1U, 1U, 0U, 0U, 1U, 0U};
    const uint8_t zero = 0x00U;
    uint8_t actual = 0xFFU;
    struct choice_driver *choices = create_replay(states, 9U);
    struct fsim_device *device = create_programmed_device(&one_byte_geometry, initial_bytes);

    run_torn_erase(device, choices);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, &zero, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, &actual, 1U));
    TEST_ASSERT_EQUAL_UINT8(0x00U, actual);
    choice_driver_destroy(choices);
    fsim_device_destroy(device);
}

/* A phase-0 cut keeps the weak mark of an earlier cut. The recovery phase leaves the sector at 0xFF
 * and weak. A torn erase in phase 0 with every draw 0 keeps 0xFF, and a program of zeroes is still
 * refused with no driver attached. */
static void test_phase_zero_keeps_an_earlier_weak_mark(void)
{
    const uint32_t recovery_states[1] = {2U};
    const uint32_t states[9] = {0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    const uint32_t bounds[9] = {3U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U};
    struct choice_driver *recovery_choices = create_replay(recovery_states, 1U);
    struct choice_driver *choices = create_replay(states, 9U);
    struct fsim_device *device = create_programmed_device(&one_byte_geometry, initial_bytes);

    run_torn_erase(device, recovery_choices);
    run_torn_erase(device, choices);

    assert_draws(choices, states, bounds, 9U);
    assert_byte_state(device, 0U, 0xFFU, 0x00U);
    assert_sector_is_weak(device);
    choice_driver_destroy(choices);
    choice_driver_destroy(recovery_choices);
    fsim_device_destroy(device);
}

/* The failed erase of a worn sector marks it weak in phase 0 too. A program of zeroes over its 0xB2
 * draws the end-of-life outcome 0, which lets the program run, and then one weak draw for each 1
 * bit that becomes 0: bits 1, 4, 5 and 7. The draws 0 (unchanged), 1 (programmed), 2 (unstable) and
 * 1 store 0x22 and leave the unstable mask at 0x20. */
static void test_failed_erase_of_worn_sector_marks_it_weak_in_phase_zero(void)
{
    const uint32_t erase_states[10] = {1U, 0U, 1U, 0U, 1U, 1U, 0U, 0U, 1U, 0U};
    const uint32_t program_states[5] = {0U, 0U, 1U, 2U, 1U};
    const uint32_t program_bounds[5] = {2U, 3U, 3U, 3U, 3U};
    const uint8_t zero = 0x00U;
    struct fsim_profile profile = fsim_profile_pre_programming_nor;
    struct choice_driver *erase_choices = create_replay(erase_states, 10U);
    struct choice_driver *program_choices = create_replay(program_states, 5U);
    struct fsim_device *device = NULL;

    profile.endurance_erases = 1U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&one_byte_geometry, &profile, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, erase_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, fsim_erase_sector(device, 0U));
    assert_byte_state(device, 0U, 0xB2U, 0x00U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, program_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, &zero, 1U));

    assert_draws(program_choices, program_states, program_bounds, 5U);
    assert_byte_state(device, 0U, 0x22U, 0x20U);
    choice_driver_destroy(program_choices);
    choice_driver_destroy(erase_choices);
    fsim_device_destroy(device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_pre_program_phase_keeps_or_programs_each_bit);
    RUN_TEST(test_pre_program_phase_keeps_an_unstable_bit_unstable);
    RUN_TEST(test_erase_phase_reads_zero_one_or_unstable_per_bit);
    RUN_TEST(test_recovery_phase_sets_every_bit_one_without_a_draw);
    RUN_TEST(test_pre_program_erase_choice_exhaustion_preserves_flash);
    RUN_TEST(test_pre_program_erase_applies_bits_in_byte_order);
    RUN_TEST(test_pre_program_erase_resolves_deferred_bytes_before_its_phase);
    RUN_TEST(test_failed_erase_of_worn_sector_applies_the_pre_program_phase);
    RUN_TEST(test_pre_program_phase_leaves_the_sector_not_weak);
    RUN_TEST(test_phase_zero_keeps_an_earlier_weak_mark);
    RUN_TEST(test_failed_erase_of_worn_sector_marks_it_weak_in_phase_zero);
    return UNITY_END();
}
