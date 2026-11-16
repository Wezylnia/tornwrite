#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "unity.h"

/* The program that settles. The device has 4 sectors of one byte, read and programmed one byte at
 * a time, so each byte can be made weak on its own. A torn program of 0xA5 over an erased byte has
 * the eligible bits 0xFF & ~0xA5 = 0x5A, which are bits 1, 3, 4 and 6. In the default mode, the
 * draws {0, 2, 2, 2, 2} complete no unit and make the four bits unstable, so the byte holds 0xFF
 * with the unstable mask 0x5A. In resolution at first access, the draw {0} defers the bits, and the
 * first access draws their state: 2 is unstable.
 *
 * A completed program takes effect as old AND requested. With the switch on, it then removes the
 * unstable mark of each bit it requests to clear: mask & ~requested. The mark of a bit that it
 * requests to keep stays. A byte left with no unstable bit also loses its last read value. A
 * program into a weak sector is a normal program with no draw. The completed units of an
 * interrupted program follow the same rule; the interrupted unit draws as before.
 * fsim_device_save_image refuses a profile that sets the switch. */

static const struct fsim_geometry byte_sectors = {1U, 4U, 1U, 1U};
static const uint8_t torn_value = 0xA5U;
static const uint32_t all_bits_unstable[5] = {0U, 2U, 2U, 2U, 2U};
static const uint32_t no_unit_completed[1] = {0U};
static const uint32_t eight_bits_unchanged[8] = {1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};

void setUp(void)
{
}

void tearDown(void)
{
}

static struct fsim_device *create_device_from(const struct fsim_profile *profile, bool resolves)
{
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_create(&byte_sectors, profile, &device));
    if (resolves) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 1U));
    }
    return device;
}

static struct fsim_device *create_device(bool settles, bool resolves)
{
    struct fsim_profile profile = fsim_profile_generic_nor;

    profile.program_settles_unstable_bits = settles;
    return create_device_from(&profile, resolves);
}

static struct choice_driver *create_replay(const uint32_t *values, size_t value_count)
{
    struct choice_driver *driver = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(values, value_count, &driver));
    return driver;
}

/* Interrupts a program of `length` bytes at `address` with the draws `values`, then reopens the
 * device. The cut is armed at the next operation. */
static void tear_program(struct fsim_device *device, size_t address, const uint8_t *requested,
                         size_t length, const uint32_t *values, size_t value_count)
{
    struct choice_driver *torn_choices = create_replay(values, value_count);
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              device, stats.operation_count + 1U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, address, requested, length));
    choice_driver_destroy(torn_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
}

/* Interrupts the erase of `sector` with the draws `values`, which makes the sector weak, then
 * reopens the device. */
static void tear_erase(struct fsim_device *device, size_t sector, const uint32_t *values,
                       size_t value_count)
{
    struct choice_driver *torn_choices = create_replay(values, value_count);
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_torn_erase(device, stats.operation_count + 1U, sector, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, sector));
    choice_driver_destroy(torn_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
}

/* Leaves the byte at `address` holding 0xFF with the unstable mask 0x5A, in the default mode. */
static void make_unstable_byte(struct fsim_device *device, size_t address)
{
    tear_program(device, address, &torn_value, 1U, all_bits_unstable, 5U);
}

/* Leaves the bits 0x5A of the byte at `address` deferred, in resolution at first access. */
static void defer_byte(struct fsim_device *device, size_t address)
{
    tear_program(device, address, &torn_value, 1U, no_unit_completed, 1U);
}

/* Makes the sector of the byte at `sector` weak without changing its byte: every bit chooses
 * unchanged. */
static void make_weak_sector(struct fsim_device *device, size_t sector)
{
    tear_erase(device, sector, eight_bits_unchanged, 8U);
}

/* Programs `length` bytes with `values` attached as the choice driver, or with no driver when
 * `values` is NULL. Returns the status, and stores the number of values drawn in `*drawn_out` when
 * it is not NULL. */
static enum fsim_status program_with(struct fsim_device *device, size_t address,
                                     const uint8_t *requested, size_t length,
                                     const uint32_t *values, size_t value_count, size_t *drawn_out)
{
    struct choice_driver *choices = values == NULL ? NULL : create_replay(values, value_count);
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    const enum fsim_status status = fsim_program(device, address, requested, length);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    if (choices != NULL) {
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                              choice_get_recorded(choices, &recorded, &recorded_count));
        choice_driver_destroy(choices);
    }
    if (drawn_out != NULL) {
        *drawn_out = recorded_count;
    }
    return status;
}

/* Reads the byte at `address` with the given values and checks the value read. */
static void read_byte(struct fsim_device *device, size_t address, const uint32_t *values,
                      size_t value_count, uint8_t expected)
{
    struct choice_driver *choices = create_replay(values, value_count);
    uint8_t buffer[1] = {0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, address, buffer, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    TEST_ASSERT_EQUAL_HEX8(expected, buffer[0]);
    choice_driver_destroy(choices);
}

/* Checks every field of the state of the byte at `address`. The output starts filled with 0xA5, so
 * a field that the query leaves unwritten fails. */
static void expect_byte(const struct fsim_device *device, size_t address, uint8_t stored,
                        uint8_t unstable, uint8_t deferred, enum fsim_last_read last_read)
{
    struct fsim_byte_state state;

    memset(&state, 0xA5, sizeof(state));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_byte_state(device, address, &state));
    TEST_ASSERT_EQUAL_HEX8(stored, state.stored_value);
    TEST_ASSERT_EQUAL_HEX8(unstable, state.unstable_mask);
    TEST_ASSERT_EQUAL_HEX8(deferred, state.deferred_mask);
    TEST_ASSERT_EQUAL_INT(last_read, state.last_read);
}

/* Byte 2 holds 0xFF with the unstable mask 0x5A. A completed program of `requested` is made in the
 * default mode, with no driver attached. */
static void check_program_over_unstable_byte(bool settles, uint8_t requested,
                                             uint8_t expected_stored, uint8_t expected_unstable)
{
    struct fsim_device *device = create_device(settles, false);

    make_unstable_byte(device, 2U);
    expect_byte(device, 2U, 0xFFU, 0x5AU, 0x00U, FSIM_LAST_READ_NONE);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_with(device, 2U, &requested, 1U, NULL, 0U, NULL));
    expect_byte(device, 2U, expected_stored, expected_unstable, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* Requested 0x00 clears every bit. With the switch on, the four unstable bits are settled: the
 * byte holds 0xFF & 0x00 = 0x00 and no mark. */
static void test_program_of_zero_settles_every_unstable_bit_when_the_switch_is_on(void)
{
    check_program_over_unstable_byte(true, 0x00U, 0x00U, 0x00U);
}

/* Requested 0xB5 = 1011 0101 clears bits 1, 3 and 6 and keeps bit 4. The unstable bits are 1, 3, 4
 * and 6, so with the switch on the mark of bit 4 stays: mask 0x5A & 0xB5 = 0x10. The byte holds
 * 0xFF & 0xB5 = 0xB5. */
static void test_program_settles_the_bits_it_clears_and_keeps_the_mark_of_the_bit_it_keeps(void)
{
    check_program_over_unstable_byte(true, 0xB5U, 0xB5U, 0x10U);
}

/* Requested 0xFF clears no bit, so no mark is removed and the byte keeps 0xFF. */
static void test_program_of_all_ones_keeps_every_unstable_mark_when_the_switch_is_on(void)
{
    check_program_over_unstable_byte(true, 0xFFU, 0xFFU, 0x5AU);
}

/* With the switch off the byte holds the same bits, and each mark stays, as the row Program over
 * an unstable bit says. */
static void test_program_of_zero_keeps_every_unstable_mark_when_the_switch_is_off(void)
{
    check_program_over_unstable_byte(false, 0x00U, 0x00U, 0x5AU);
}

static void test_program_of_a_mix_keeps_every_unstable_mark_when_the_switch_is_off(void)
{
    check_program_over_unstable_byte(false, 0xB5U, 0xB5U, 0x5AU);
}

static void test_program_of_all_ones_keeps_every_unstable_mark_when_the_switch_is_off_too(void)
{
    check_program_over_unstable_byte(false, 0xFFU, 0xFFU, 0x5AU);
}

/* The generic profile as the library provides it does not settle: a program of 0x00 leaves the
 * mark 0x5A. */
static void test_the_generic_profile_does_not_settle_a_program_over_an_unstable_byte(void)
{
    const uint8_t requested = 0x00U;
    struct fsim_device *device = create_device_from(&fsim_profile_generic_nor, false);

    make_unstable_byte(device, 2U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_with(device, 2U, &requested, 1U, NULL, 0U, NULL));
    expect_byte(device, 2U, 0x00U, 0x5AU, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* After the program of 0xB5 the byte holds 0xB5 with the mark 0x10. A read draws one value, for the
 * one unstable bit: 0 clears bit 4, 0xB5 & ~0x10 = 0xA5, and 1 sets it, 0xB5. */
static void test_read_after_a_partial_settling_draws_only_for_the_bit_that_stays_unstable(void)
{
    const uint32_t reads_zero[1] = {0U};
    const uint32_t reads_one[1] = {1U};
    const uint8_t requested = 0xB5U;
    struct fsim_device *device = create_device(true, false);

    make_unstable_byte(device, 2U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_with(device, 2U, &requested, 1U, NULL, 0U, NULL));
    read_byte(device, 2U, reads_zero, 1U, 0xA5U);
    read_byte(device, 2U, reads_one, 1U, 0xB5U);
    fsim_device_destroy(device);
}

/* Bytes 0 and 3 are the first and the last byte of the device, and both are unstable. A program of
 * four bytes {0x00, 0xFF, 0xFF, 0xB5} settles byte 0 as in the first test (0x00, no mark), leaves
 * the bytes 1 and 2, which have no mark, at 0xFF, and settles byte 3 as in the second test (0xB5,
 * mark 0x10). */
static void test_program_of_the_whole_device_settles_the_first_and_the_last_byte(void)
{
    const uint8_t requested[4] = {0x00U, 0xFFU, 0xFFU, 0xB5U};
    struct fsim_device *device = create_device(true, false);

    make_unstable_byte(device, 0U);
    make_unstable_byte(device, 3U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_with(device, 0U, requested, 4U, NULL, 0U, NULL));
    expect_byte(device, 0U, 0x00U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    expect_byte(device, 1U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    expect_byte(device, 2U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    expect_byte(device, 3U, 0xB5U, 0x10U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* A torn erase of sector 0 with every bit unchanged makes it weak and leaves byte 0 at 0xFF. With
 * the switch on, the program of 0xA5 is a normal program: the byte holds 0xA5 with no mark, and a
 * driver with four values attached is not asked for any. */
static void test_program_into_a_weak_sector_draws_nothing_when_the_switch_is_on(void)
{
    const uint32_t unused[4] = {2U, 2U, 2U, 2U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(true, false);

    make_weak_sector(device, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          program_with(device, 0U, &torn_value, 1U, unused, 4U, &drawn));
    TEST_ASSERT_EQUAL_UINT(0U, drawn);
    expect_byte(device, 0U, 0xA5U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* With the switch on, a program into a weak sector needs no driver. */
static void test_program_into_a_weak_sector_needs_no_driver_when_the_switch_is_on(void)
{
    struct fsim_device *device = create_device(true, false);

    make_weak_sector(device, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          program_with(device, 0U, &torn_value, 1U, NULL, 0U, NULL));
    expect_byte(device, 0U, 0xA5U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* With the switch off, the same program with no driver returns CHOICE_ERROR and leaves 0xFF. */
static void test_program_into_a_weak_sector_needs_a_driver_when_the_switch_is_off(void)
{
    struct fsim_device *device = create_device(false, false);

    make_weak_sector(device, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR,
                          program_with(device, 0U, &torn_value, 1U, NULL, 0U, NULL));
    expect_byte(device, 0U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* With the switch off, the four eligible bits 1, 3, 4 and 6 draw in that order: 0 unchanged sets
 * bit 1, 1 programmed leaves bit 3 cleared, 2 unstable sets bit 4 and marks it, and 1 programmed
 * leaves bit 6 cleared. The byte holds 0xA5 | 0x02 | 0x10 = 0xB7 with the mark 0x10. */
static void test_program_into_a_weak_sector_draws_each_eligible_bit_when_the_switch_is_off(void)
{
    const uint32_t states[4] = {0U, 1U, 2U, 1U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(false, false);

    make_weak_sector(device, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          program_with(device, 0U, &torn_value, 1U, states, 4U, &drawn));
    TEST_ASSERT_EQUAL_UINT(4U, drawn);
    expect_byte(device, 0U, 0xB7U, 0x10U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* Byte 0 holds 0xA5. A torn erase with the bits 0 to 3 unstable and the bits 4 to 7 unchanged
 * leaves 0xA5 with the mark 0x0F, and the sector weak. A program of 0x3C = 0011 1100 clears the
 * bits 0, 1, 6 and 7 and keeps the others. With the switch on it draws nothing and settles the
 * marked bits it clears, 0x0F & ~0x3C = 0x03, so the mark is 0x0C and the byte holds
 * 0xA5 & 0x3C = 0x24. */
static void prepare_weak_byte_with_unstable_low_bits(struct fsim_device *device)
{
    const uint32_t low_bits_unstable[8] = {2U, 2U, 2U, 2U, 1U, 1U, 1U, 1U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          program_with(device, 0U, &torn_value, 1U, NULL, 0U, NULL));
    tear_erase(device, 0U, low_bits_unstable, 8U);
    expect_byte(device, 0U, 0xA5U, 0x0FU, 0x00U, FSIM_LAST_READ_NONE);
}

static void test_program_over_unstable_bits_of_a_weak_sector_settles_them_without_a_draw(void)
{
    const uint8_t requested = 0x3CU;
    struct fsim_device *device = create_device(true, false);

    prepare_weak_byte_with_unstable_low_bits(device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_with(device, 0U, &requested, 1U, NULL, 0U, NULL));
    expect_byte(device, 0U, 0x24U, 0x0CU, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* With the switch off, the eligible bits are those that are one before and zero after:
 * 0xA5 & ~0x24 = 0x81, bits 0 and 7. Bit 0 draws 1, programmed, and bit 7 draws 0, unchanged, so
 * it is set again: the byte holds 0x24 | 0x80 = 0xA4 and the mark stays 0x0F. */
static void test_program_over_unstable_bits_of_a_weak_sector_draws_and_keeps_marks_when_off(void)
{
    const uint8_t requested = 0x3CU;
    const uint32_t states[2] = {1U, 0U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(false, false);

    prepare_weak_byte_with_unstable_low_bits(device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          program_with(device, 0U, &requested, 1U, states, 2U, &drawn));
    TEST_ASSERT_EQUAL_UINT(2U, drawn);
    expect_byte(device, 0U, 0xA4U, 0x0FU, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* Byte 2 is unstable. A torn program of {0x00, 0xA5} at byte 2 draws 1 completed unit, then the
 * four eligible bits of byte 3 as unstable. The completed unit is a completed program of byte 2:
 * with the switch on it settles every mark, so byte 2 holds 0x00 with none; the interrupted byte 3
 * holds 0xFF with the mark 0x5A. */
static void tear_two_byte_program_over_unstable_byte(struct fsim_device *device)
{
    const uint8_t requested[2] = {0x00U, 0xA5U};
    const uint32_t one_unit_then_unstable[5] = {1U, 2U, 2U, 2U, 2U};

    make_unstable_byte(device, 2U);
    tear_program(device, 2U, requested, 2U, one_unit_then_unstable, 5U);
}

static void test_completed_unit_of_an_interrupted_program_settles_when_the_switch_is_on(void)
{
    struct fsim_device *device = create_device(true, false);

    tear_two_byte_program_over_unstable_byte(device);
    expect_byte(device, 2U, 0x00U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    expect_byte(device, 3U, 0xFFU, 0x5AU, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

static void
test_completed_unit_of_an_interrupted_program_keeps_its_marks_when_the_switch_is_off(void)
{
    struct fsim_device *device = create_device(false, false);

    tear_two_byte_program_over_unstable_byte(device);
    expect_byte(device, 2U, 0x00U, 0x5AU, 0x00U, FSIM_LAST_READ_NONE);
    expect_byte(device, 3U, 0xFFU, 0x5AU, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* The interrupted unit is not a completed program. A torn program of 0x00 over the unstable byte 2
 * completes no unit; all eight bits are eligible (0xFF & ~0x00) and draw programmed, so the byte
 * holds 0x00, and the mark 0x5A stays even with the switch on. */
static void test_interrupted_unit_keeps_the_marks_of_its_byte_when_the_switch_is_on(void)
{
    const uint8_t requested = 0x00U;
    const uint32_t completed_none_then_programmed[9] = {0U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
    struct fsim_device *device = create_device(true, false);

    make_unstable_byte(device, 2U);
    tear_program(device, 2U, &requested, 1U, completed_none_then_programmed, 9U);
    expect_byte(device, 2U, 0x00U, 0x5AU, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* Sector 0 is weak. A torn program of {0xA5, 0x5A} at byte 0 completes 1 unit, so byte 0 is a
 * completed unit in a weak sector. With the switch on it is a normal program and draws nothing:
 * byte 0 holds 0xA5. The interrupted byte 1 has the eligible bits 0xFF & ~0x5A = 0xA5, drawn as
 * unstable: it holds 0xFF with the mark 0xA5. The five values are all that the program draws. */
static void tear_two_byte_program_into_a_weak_sector(struct fsim_device *device,
                                                     const uint32_t *values, size_t value_count)
{
    const uint8_t requested[2] = {0xA5U, 0x5AU};

    make_weak_sector(device, 0U);
    tear_program(device, 0U, requested, 2U, values, value_count);
}

static void test_completed_unit_in_a_weak_sector_draws_nothing_when_the_switch_is_on(void)
{
    const uint32_t one_unit_then_unstable[5] = {1U, 2U, 2U, 2U, 2U};
    struct fsim_device *device = create_device(true, false);

    tear_two_byte_program_into_a_weak_sector(device, one_unit_then_unstable, 5U);
    expect_byte(device, 0U, 0xA5U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    expect_byte(device, 1U, 0xFFU, 0xA5U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* With the switch off, the completed unit in the weak sector draws its four eligible bits
 * (1, 3, 4, 6) first; all unchanged sets them again, so byte 0 holds 0xA5 | 0x5A = 0xFF. */
static void test_completed_unit_in_a_weak_sector_draws_when_the_switch_is_off(void)
{
    const uint32_t one_unit_unchanged_then_unstable[9] = {1U, 0U, 0U, 0U, 0U, 2U, 2U, 2U, 2U};
    struct fsim_device *device = create_device(false, false);

    tear_two_byte_program_into_a_weak_sector(device, one_unit_unchanged_then_unstable, 9U);
    expect_byte(device, 0U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    expect_byte(device, 1U, 0xFFU, 0xA5U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* Resolution at first access. Byte 2 is deferred with the bits 0x5A, and a program of `requested`
 * draws their state first, 2 unstable, which is the one draw it makes. */
static void check_program_over_deferred_byte(bool settles, uint8_t requested,
                                             uint8_t expected_stored, uint8_t expected_unstable)
{
    const uint32_t first_access_unstable[1] = {2U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(settles, true);

    defer_byte(device, 2U);
    expect_byte(device, 2U, 0xFFU, 0x00U, 0x5AU, FSIM_LAST_READ_NONE);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_with(device, 2U, &requested, 1U,
                                                       first_access_unstable, 1U, &drawn));
    TEST_ASSERT_EQUAL_UINT(1U, drawn);
    expect_byte(device, 2U, expected_stored, expected_unstable, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

static void test_resolving_program_of_zero_settles_the_unstable_bits_it_resolves(void)
{
    check_program_over_deferred_byte(true, 0x00U, 0x00U, 0x00U);
}

static void test_resolving_program_of_a_mix_keeps_the_mark_of_the_bit_it_keeps(void)
{
    check_program_over_deferred_byte(true, 0xB5U, 0xB5U, 0x10U);
}

static void test_resolving_program_of_all_ones_keeps_the_resolved_marks(void)
{
    check_program_over_deferred_byte(true, 0xFFU, 0xFFU, 0x5AU);
}

static void test_resolving_program_of_zero_keeps_the_resolved_marks_when_the_switch_is_off(void)
{
    check_program_over_deferred_byte(false, 0x00U, 0x00U, 0x5AU);
}

static void test_resolving_program_of_a_mix_keeps_the_resolved_marks_when_the_switch_is_off(void)
{
    check_program_over_deferred_byte(false, 0xB5U, 0xB5U, 0x5AU);
}

static void test_resolving_program_of_all_ones_keeps_the_resolved_marks_when_the_switch_is_off(void)
{
    check_program_over_deferred_byte(false, 0xFFU, 0xFFU, 0x5AU);
}

/* Byte 2 is read with the draws {2, 1}: state unstable, value 1, so it holds 0xFF with the mark
 * 0x5A and the last value 1. With the switch on, a program of 0xB5 leaves the mark 0x10 and keeps
 * the last value, which still belongs to the bit that stays unstable. A program of 0x00 then
 * settles that bit: no mark is left, and the last value is cleared. */
static void prepare_read_unstable_byte(struct fsim_device *device)
{
    const uint32_t unstable_then_one[2] = {2U, 1U};

    defer_byte(device, 2U);
    read_byte(device, 2U, unstable_then_one, 2U, 0xFFU);
    expect_byte(device, 2U, 0xFFU, 0x5AU, 0x00U, FSIM_LAST_READ_ONE);
}

static void test_program_clears_the_last_read_value_when_no_unstable_bit_is_left(void)
{
    const uint8_t mix = 0xB5U;
    const uint8_t zero = 0x00U;
    struct fsim_device *device = create_device(true, true);

    prepare_read_unstable_byte(device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_with(device, 2U, &mix, 1U, NULL, 0U, NULL));
    expect_byte(device, 2U, 0xB5U, 0x10U, 0x00U, FSIM_LAST_READ_ONE);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_with(device, 2U, &zero, 1U, NULL, 0U, NULL));
    expect_byte(device, 2U, 0x00U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* With the switch off, the same program of 0xB5 keeps every mark and the last value. */
static void test_program_keeps_the_last_read_value_and_the_marks_when_the_switch_is_off(void)
{
    const uint8_t mix = 0xB5U;
    struct fsim_device *device = create_device(false, true);

    prepare_read_unstable_byte(device);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_with(device, 2U, &mix, 1U, NULL, 0U, NULL));
    expect_byte(device, 2U, 0xB5U, 0x5AU, 0x00U, FSIM_LAST_READ_ONE);
    fsim_device_destroy(device);
}

/* In resolution at first access, a torn erase of sector 0 with every bit unchanged makes it weak,
 * and the program of 0xA5 with the switch on and no driver is a normal program. */
static void test_resolving_program_into_a_weak_sector_needs_no_driver_when_the_switch_is_on(void)
{
    struct fsim_device *device = create_device(true, true);

    make_weak_sector(device, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          program_with(device, 0U, &torn_value, 1U, NULL, 0U, NULL));
    expect_byte(device, 0U, 0xA5U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

static void test_resolving_program_into_a_weak_sector_needs_a_driver_when_the_switch_is_off(void)
{
    struct fsim_device *device = create_device(false, true);

    make_weak_sector(device, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR,
                          program_with(device, 0U, &torn_value, 1U, NULL, 0U, NULL));
    expect_byte(device, 0U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* Byte 2 is read as unstable (mark 0x5A, last value 1). A torn program of {0x00, 0xA5} at byte 2
 * draws 1 completed unit; byte 3 is the interrupted unit, whose eligible bits 0x5A are deferred.
 * With the switch on, the completed byte 2 holds 0x00 with no mark and no last value; with it off
 * the mark and the last value stay. */
static void tear_two_byte_program_over_read_unstable_byte(struct fsim_device *device)
{
    const uint8_t requested[2] = {0x00U, 0xA5U};
    const uint32_t one_unit[1] = {1U};

    prepare_read_unstable_byte(device);
    tear_program(device, 2U, requested, 2U, one_unit, 1U);
}

static void test_resolving_completed_unit_settles_and_the_interrupted_unit_is_deferred(void)
{
    struct fsim_device *device = create_device(true, true);

    tear_two_byte_program_over_read_unstable_byte(device);
    expect_byte(device, 2U, 0x00U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    expect_byte(device, 3U, 0xFFU, 0x00U, 0x5AU, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

static void test_resolving_completed_unit_keeps_its_marks_when_the_switch_is_off(void)
{
    struct fsim_device *device = create_device(false, true);

    tear_two_byte_program_over_read_unstable_byte(device);
    expect_byte(device, 2U, 0x00U, 0x5AU, 0x00U, FSIM_LAST_READ_ONE);
    expect_byte(device, 3U, 0xFFU, 0x00U, 0x5AU, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_program_of_zero_settles_every_unstable_bit_when_the_switch_is_on);
    RUN_TEST(test_program_settles_the_bits_it_clears_and_keeps_the_mark_of_the_bit_it_keeps);
    RUN_TEST(test_program_of_all_ones_keeps_every_unstable_mark_when_the_switch_is_on);
    RUN_TEST(test_program_of_zero_keeps_every_unstable_mark_when_the_switch_is_off);
    RUN_TEST(test_program_of_a_mix_keeps_every_unstable_mark_when_the_switch_is_off);
    RUN_TEST(test_program_of_all_ones_keeps_every_unstable_mark_when_the_switch_is_off_too);
    RUN_TEST(test_the_generic_profile_does_not_settle_a_program_over_an_unstable_byte);
    RUN_TEST(test_read_after_a_partial_settling_draws_only_for_the_bit_that_stays_unstable);
    RUN_TEST(test_program_of_the_whole_device_settles_the_first_and_the_last_byte);
    RUN_TEST(test_program_into_a_weak_sector_draws_nothing_when_the_switch_is_on);
    RUN_TEST(test_program_into_a_weak_sector_needs_no_driver_when_the_switch_is_on);
    RUN_TEST(test_program_into_a_weak_sector_needs_a_driver_when_the_switch_is_off);
    RUN_TEST(test_program_into_a_weak_sector_draws_each_eligible_bit_when_the_switch_is_off);
    RUN_TEST(test_program_over_unstable_bits_of_a_weak_sector_settles_them_without_a_draw);
    RUN_TEST(test_program_over_unstable_bits_of_a_weak_sector_draws_and_keeps_marks_when_off);
    RUN_TEST(test_completed_unit_of_an_interrupted_program_settles_when_the_switch_is_on);
    RUN_TEST(test_completed_unit_of_an_interrupted_program_keeps_its_marks_when_the_switch_is_off);
    RUN_TEST(test_interrupted_unit_keeps_the_marks_of_its_byte_when_the_switch_is_on);
    RUN_TEST(test_completed_unit_in_a_weak_sector_draws_nothing_when_the_switch_is_on);
    RUN_TEST(test_completed_unit_in_a_weak_sector_draws_when_the_switch_is_off);
    RUN_TEST(test_resolving_program_of_zero_settles_the_unstable_bits_it_resolves);
    RUN_TEST(test_resolving_program_of_a_mix_keeps_the_mark_of_the_bit_it_keeps);
    RUN_TEST(test_resolving_program_of_all_ones_keeps_the_resolved_marks);
    RUN_TEST(test_resolving_program_of_zero_keeps_the_resolved_marks_when_the_switch_is_off);
    RUN_TEST(test_resolving_program_of_a_mix_keeps_the_resolved_marks_when_the_switch_is_off);
    RUN_TEST(test_resolving_program_of_all_ones_keeps_the_resolved_marks_when_the_switch_is_off);
    RUN_TEST(test_program_clears_the_last_read_value_when_no_unstable_bit_is_left);
    RUN_TEST(test_program_keeps_the_last_read_value_and_the_marks_when_the_switch_is_off);
    RUN_TEST(test_resolving_program_into_a_weak_sector_needs_no_driver_when_the_switch_is_on);
    RUN_TEST(test_resolving_program_into_a_weak_sector_needs_a_driver_when_the_switch_is_off);
    RUN_TEST(test_resolving_completed_unit_settles_and_the_interrupted_unit_is_deferred);
    RUN_TEST(test_resolving_completed_unit_keeps_its_marks_when_the_switch_is_off);
    return UNITY_END();
}
