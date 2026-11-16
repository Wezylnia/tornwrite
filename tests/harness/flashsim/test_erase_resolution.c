#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "unity.h"

/* An interrupted erase that is resolved at first access. The devices resolve at first access, with
 * a bound of one value change, and resolve erases with a bound of deviations. Sector 0 of 16 bytes
 * holds the pattern 0x00, 0xA5, 0xFF, 0x0F in bytes 0 to 3 and 0xFF elsewhere. A torn erase of
 * sector 0 draws its base from the torn driver: 0 erased, 1 unchanged. Each byte whose stored value
 * is not 0xFF becomes deferred: its old value stays, its deferred mask holds the bits that differ
 * from 0xFF (0xFF, 0x5A, 0x00, 0xF0 for the pattern), and it keeps the base. The first access of a
 * deferred byte draws one outcome from the device driver while the device has taken fewer
 * deviations than its bound: 0 the base, 1 the other result, 2 unstable. The erased result is 0xFF,
 * the other is the old value, and each outcome other than the base is one deviation. At the bound
 * the byte takes the base with no draw. The unstable bits are those of the deferred mask: a read
 * draws one value for them, 0 keeps them as stored and 1 sets them.
 * fsim_device_resolve_erases_at_first_access returns INVALID_ARGUMENT for a NULL device, a device
 * that has run an operation and a device that does not resolve at first access, and
 * UNSUPPORTED_PROFILE for a profile whose erase starts with a pre-program step; it has no other
 * status. fsim_device_get_erase_base returns INVALID_ARGUMENT for NULL inputs and OUT_OF_RANGE for
 * an address past the device; it has no other status. */

static const struct fsim_geometry two_sectors = {16U, 2U, 1U, 1U};
static const uint8_t pattern[4] = {0x00U, 0xA5U, 0xFFU, 0x0FU};
static const uint8_t pattern_with_one_old_value_changed[4] = {0x00U, 0xA4U, 0xFFU, 0x0FU};
enum { BASE_ERASED = 0, BASE_UNCHANGED = 1 };

void setUp(void)
{
}

void tearDown(void)
{
}

static struct fsim_device *create_device(uint32_t max_value_changes, uint32_t max_erase_deviations)
{
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&two_sectors, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_resolve_at_first_access(device, max_value_changes));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_resolve_erases_at_first_access(device, max_erase_deviations));
    return device;
}

static struct choice_driver *create_replay(const uint32_t *values, size_t value_count)
{
    struct choice_driver *driver = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(values, value_count, &driver));
    return driver;
}

/* Interrupts a torn erase of `sector_index` whose base draw is `base`, and reopens the device. */
static void interrupt_erase(struct fsim_device *device, size_t sector_index, uint32_t base)
{
    const uint32_t torn_values[1] = {base};
    struct choice_driver *torn_choices = create_replay(torn_values, 1U);
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_torn_erase(device, stats.operation_count + 1U, sector_index, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, sector_index));
    choice_driver_destroy(torn_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
}

static struct fsim_device *create_with_interrupted_erase(uint32_t max_value_changes,
                                                         uint32_t max_erase_deviations,
                                                         uint32_t base)
{
    struct fsim_device *device = create_device(max_value_changes, max_erase_deviations);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, pattern, sizeof(pattern)));
    interrupt_erase(device, 0U, base);
    return device;
}

/* Reads `length` bytes with `values` attached as the choice driver, or with no driver when
 * `values` is NULL. Returns the status and stores the number of values drawn in `*drawn_out`. */
static enum fsim_status read_bytes(struct fsim_device *device, size_t address, uint8_t *buffer,
                                   size_t length, const uint32_t *values, size_t value_count,
                                   size_t *drawn_out)
{
    struct choice_driver *choices = values == NULL ? NULL : create_replay(values, value_count);
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    const enum fsim_status status = fsim_read(device, address, buffer, length);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    if (choices != NULL) {
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                              choice_get_recorded(choices, &recorded, &recorded_count));
        choice_driver_destroy(choices);
    }
    *drawn_out = recorded_count;
    return status;
}

/* Programs `length` bytes with `values` attached as the choice driver. Returns the status and
 * stores the number of values drawn in `*drawn_out`. */
static enum fsim_status program_bytes(struct fsim_device *device, size_t address,
                                      const uint8_t *data, size_t length, const uint32_t *values,
                                      size_t value_count, size_t *drawn_out)
{
    struct choice_driver *choices = values == NULL ? NULL : create_replay(values, value_count);
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    const enum fsim_status status = fsim_program(device, address, data, length);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    if (choices != NULL) {
        TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                              choice_get_recorded(choices, &recorded, &recorded_count));
        choice_driver_destroy(choices);
    }
    *drawn_out = recorded_count;
    return status;
}

/* Checks every field of the state of the byte at `address`, and its base. The byte state starts
 * filled with 0xA5, and the base starts at a value other than the expected one, so a field that a
 * query leaves unwritten fails. */
static void expect_byte(const struct fsim_device *device, size_t address, uint8_t stored,
                        uint8_t unstable, uint8_t deferred, enum fsim_last_read last_read,
                        enum fsim_erase_base base)
{
    struct fsim_byte_state state;
    enum fsim_erase_base stored_base =
        base == FSIM_ERASE_BASE_UNCHANGED ? FSIM_ERASE_BASE_ERASED : FSIM_ERASE_BASE_UNCHANGED;

    memset(&state, 0xA5, sizeof(state));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_byte_state(device, address, &state));
    TEST_ASSERT_EQUAL_HEX8(stored, state.stored_value);
    TEST_ASSERT_EQUAL_HEX8(unstable, state.unstable_mask);
    TEST_ASSERT_EQUAL_HEX8(deferred, state.deferred_mask);
    TEST_ASSERT_EQUAL_INT(last_read, state.last_read);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_get_erase_base(device, address, &stored_base));
    TEST_ASSERT_EQUAL_INT(base, stored_base);
}

/* Checks the bytes 0 to 4 of sector 0 and the first byte of sector 1 after an interrupted erase
 * with the base `base`: the pattern bytes that are not 0xFF are deferred with the base. */
static void expect_interrupted_pattern(const struct fsim_device *device, enum fsim_erase_base base)
{
    expect_byte(device, 0U, 0x00U, 0x00U, 0xFFU, FSIM_LAST_READ_NONE, base);
    expect_byte(device, 1U, 0xA5U, 0x00U, 0x5AU, FSIM_LAST_READ_NONE, base);
    expect_byte(device, 2U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    expect_byte(device, 3U, 0x0FU, 0x00U, 0xF0U, FSIM_LAST_READ_NONE, base);
    expect_byte(device, 4U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    expect_byte(device, 16U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
}

/* Leaves the byte at `address` stored at `old_value` with every bit of `old_value` unstable and a
 * last read value of 0: a program of `old_value` makes it hold that value, a torn program of 0x00
 * with no completed unit defers its set bits, and the first read draws the state 2, unstable, and
 * the value 0. */
static void make_unstable_byte(struct fsim_device *device, size_t address, uint8_t old_value)
{
    const uint32_t no_unit_completed[1] = {0U};
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    const uint8_t zero = 0x00U;
    uint8_t read_value = 0xA5U;
    size_t drawn = SIZE_MAX;
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, address, &old_value, 1U));
    struct choice_driver *torn_choices = create_replay(no_unit_completed, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              device, stats.operation_count + 1U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, address, &zero, 1U));
    choice_driver_destroy(torn_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_bytes(device, address, &read_value, 1U,
                                                     unstable_then_zero, 2U, &drawn));
    expect_byte(device, address, old_value, old_value, 0x00U, FSIM_LAST_READ_ZERO,
                FSIM_ERASE_BASE_NONE);
}

/* The erased base defers the bytes 0, 1 and 3 and keeps their old values. */
static void test_interrupted_erase_with_the_erased_base_defers_each_byte_that_is_not_erased(void)
{
    struct fsim_device *device = create_with_interrupted_erase(1U, 1U, BASE_ERASED);

    expect_interrupted_pattern(device, FSIM_ERASE_BASE_ERASED);
    fsim_device_destroy(device);
}

/* The unchanged base defers the same bytes. */
static void test_interrupted_erase_with_the_unchanged_base_defers_each_byte_that_is_not_erased(void)
{
    struct fsim_device *device = create_with_interrupted_erase(1U, 1U, BASE_UNCHANGED);

    expect_interrupted_pattern(device, FSIM_ERASE_BASE_UNCHANGED);
    fsim_device_destroy(device);
}

/* Byte 1 of a device with the base `base` and the bound `max_erase_deviations` is read with
 * `values`. The read returns `expected`, draws every value, and leaves the byte with `stored`,
 * `unstable` and `last_read`, with nothing deferred and no base. */
static void check_first_read_of_byte_one(uint32_t base, uint32_t max_erase_deviations,
                                         const uint32_t *values, size_t value_count,
                                         uint8_t expected, uint8_t stored, uint8_t unstable,
                                         enum fsim_last_read last_read)
{
    uint8_t read_value = 0U;
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_interrupted_erase(1U, max_erase_deviations, base);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 1U, &read_value, 1U, values, value_count, &drawn));
    TEST_ASSERT_EQUAL_HEX8(expected, read_value);
    TEST_ASSERT_EQUAL_UINT(value_count, drawn);
    expect_byte(device, 1U, stored, unstable, 0x00U, last_read, FSIM_ERASE_BASE_NONE);
    fsim_device_destroy(device);
}

/* The erased base, outcome 0, the base: byte 1 becomes 0xFF. */
static void test_erased_base_first_read_with_the_base_outcome_erases_the_byte(void)
{
    const uint32_t base_outcome[1] = {0U};

    check_first_read_of_byte_one(BASE_ERASED, 1U, base_outcome, 1U, 0xFFU, 0xFFU, 0x00U,
                                 FSIM_LAST_READ_NONE);
}

/* The erased base, outcome 1, the other result: byte 1 keeps 0xA5. */
static void test_erased_base_first_read_with_the_other_outcome_keeps_the_old_value(void)
{
    const uint32_t other_outcome[1] = {1U};

    check_first_read_of_byte_one(BASE_ERASED, 1U, other_outcome, 1U, 0xA5U, 0xA5U, 0x00U,
                                 FSIM_LAST_READ_NONE);
}

/* The erased base, outcome 2, unstable, then the value 0: the bits 0xFF ^ 0xA5 = 0x5A are
 * unstable, the byte stays stored at 0xA5, and the value 0 reads it as 0xA5. */
static void test_erased_base_first_read_with_the_unstable_outcome_reads_zero(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};

    check_first_read_of_byte_one(BASE_ERASED, 1U, unstable_then_zero, 2U, 0xA5U, 0xA5U, 0x5AU,
                                 FSIM_LAST_READ_ZERO);
}

/* The same outcome with the value 1 sets the unstable bits: 0xA5 | 0x5A = 0xFF. */
static void test_erased_base_first_read_with_the_unstable_outcome_reads_one(void)
{
    const uint32_t unstable_then_one[2] = {2U, 1U};

    check_first_read_of_byte_one(BASE_ERASED, 1U, unstable_then_one, 2U, 0xFFU, 0xA5U, 0x5AU,
                                 FSIM_LAST_READ_ONE);
}

/* The unchanged base, outcome 0, the base: byte 1 keeps 0xA5. */
static void test_unchanged_base_first_read_with_the_base_outcome_keeps_the_old_value(void)
{
    const uint32_t base_outcome[1] = {0U};

    check_first_read_of_byte_one(BASE_UNCHANGED, 1U, base_outcome, 1U, 0xA5U, 0xA5U, 0x00U,
                                 FSIM_LAST_READ_NONE);
}

/* The unchanged base, outcome 1, the other result: byte 1 becomes 0xFF. */
static void test_unchanged_base_first_read_with_the_other_outcome_erases_the_byte(void)
{
    const uint32_t other_outcome[1] = {1U};

    check_first_read_of_byte_one(BASE_UNCHANGED, 1U, other_outcome, 1U, 0xFFU, 0xFFU, 0x00U,
                                 FSIM_LAST_READ_NONE);
}

/* Byte 3 holds 0x0F, so its unstable bits are 0xFF ^ 0x0F = 0xF0, not the complement of a pattern
 * of another byte: the value 1 reads 0x0F | 0xF0 = 0xFF, and the byte stays stored at 0x0F. */
static void test_unstable_outcome_marks_the_bits_that_differ_from_the_erased_value(void)
{
    const uint32_t unstable_then_one[2] = {2U, 1U};
    uint8_t read_value = 0U;
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_interrupted_erase(1U, 1U, BASE_UNCHANGED);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 3U, &read_value, 1U, unstable_then_one, 2U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_value);
    TEST_ASSERT_EQUAL_UINT(2U, drawn);
    expect_byte(device, 3U, 0x0FU, 0xF0U, 0x00U, FSIM_LAST_READ_ONE, FSIM_ERASE_BASE_NONE);
    fsim_device_destroy(device);
}

/* A byte that is already 0xFF is not deferred, so a read of bytes 2 and 4 draws nothing and needs
 * no driver. */
static void test_first_read_of_an_erased_byte_draws_nothing(void)
{
    uint8_t read_values[3] = {0U, 0U, 0U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_interrupted_erase(1U, 1U, BASE_ERASED);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 2U, read_values, 1U, NULL, 0U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_values[0]);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 4U, read_values, 3U, NULL, 0U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_values[2]);
    expect_interrupted_pattern(device, FSIM_ERASE_BASE_ERASED);
    fsim_device_destroy(device);
}

/* With the bound 0 the erased base takes the base without a draw: byte 1 reads 0xFF with no
 * driver. */
static void test_bound_zero_takes_the_erased_base_without_a_draw(void)
{
    check_first_read_of_byte_one(BASE_ERASED, 0U, NULL, 0U, 0xFFU, 0xFFU, 0x00U,
                                 FSIM_LAST_READ_NONE);
}

/* With the bound 0 the unchanged base takes the base without a draw: byte 1 reads 0xA5. */
static void test_bound_zero_takes_the_unchanged_base_without_a_draw(void)
{
    check_first_read_of_byte_one(BASE_UNCHANGED, 0U, NULL, 0U, 0xA5U, 0xA5U, 0x00U,
                                 FSIM_LAST_READ_NONE);
}

/* With the bound 1, byte 0 draws the other outcome (a deviation), so byte 1 takes the base, 0xFF,
 * with no draw: one value is drawn. */
static void test_bound_of_one_lets_only_the_first_deviation_draw(void)
{
    const uint32_t other_outcome[1] = {1U};
    uint8_t read_values[2] = {0U, 0U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_interrupted_erase(1U, 1U, BASE_ERASED);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 0U, read_values, 2U, other_outcome, 1U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0x00U, read_values[0]);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_values[1]);
    TEST_ASSERT_EQUAL_UINT(1U, drawn);
    fsim_device_destroy(device);
}

/* The base outcome is not a deviation: with the bound 1, byte 0 draws the base (0xFF) and byte 1
 * still draws, the other outcome, so it keeps 0xA5: two values are drawn. */
static void test_the_base_outcome_does_not_use_the_bound(void)
{
    const uint32_t base_then_other[2] = {0U, 1U};
    uint8_t read_values[2] = {0U, 0U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_interrupted_erase(1U, 1U, BASE_ERASED);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 0U, read_values, 2U, base_then_other, 2U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_values[0]);
    TEST_ASSERT_EQUAL_HEX8(0xA5U, read_values[1]);
    TEST_ASSERT_EQUAL_UINT(2U, drawn);
    fsim_device_destroy(device);
}

/* With the bound 2, byte 0 takes the other outcome (0x00), byte 1 the unstable outcome and the
 * value 0 (0xA5), byte 2 is erased, and byte 3 takes the base, 0xFF, with no draw: three values. */
static void test_bound_of_two_lets_two_deviations_draw(void)
{
    const uint32_t other_then_unstable_then_zero[3] = {1U, 2U, 0U};
    uint8_t read_values[4] = {0U, 0U, 0U, 0U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_interrupted_erase(1U, 2U, BASE_ERASED);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_bytes(device, 0U, read_values, 4U,
                                                     other_then_unstable_then_zero, 3U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0x00U, read_values[0]);
    TEST_ASSERT_EQUAL_HEX8(0xA5U, read_values[1]);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_values[2]);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_values[3]);
    TEST_ASSERT_EQUAL_UINT(3U, drawn);
    expect_byte(device, 1U, 0xA5U, 0x5AU, 0x00U, FSIM_LAST_READ_ZERO, FSIM_ERASE_BASE_NONE);
    fsim_device_destroy(device);
}

/* The outcome draw has the bound 3, so the value 3 is one past it: the read is refused with no
 * value recorded, and byte 1 stays deferred with its base. */
static void test_outcome_draw_one_past_its_bound_is_refused(void)
{
    const uint32_t one_past[1] = {3U};
    uint8_t read_value = 0xA5U;
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_interrupted_erase(1U, 1U, BASE_ERASED);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR,
                          read_bytes(device, 1U, &read_value, 1U, one_past, 1U, &drawn));
    TEST_ASSERT_EQUAL_UINT(0U, drawn);
    expect_interrupted_pattern(device, FSIM_ERASE_BASE_ERASED);
    fsim_device_destroy(device);
}

/* Byte 1 is unstable after the outcome 2. With one value change allowed, its first read draws the
 * value 0 (0xA5), its second the value 1 (0xFF), which is the value change, and its third keeps
 * 0xFF without a draw. The draws are 2, 1 and 0 values. */
static void test_unstable_erase_byte_follows_the_value_change_bound(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    const uint32_t one[1] = {1U};
    uint8_t read_value = 0U;
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_interrupted_erase(1U, 1U, BASE_ERASED);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 1U, &read_value, 1U, unstable_then_zero, 2U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xA5U, read_value);
    TEST_ASSERT_EQUAL_UINT(2U, drawn);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_bytes(device, 1U, &read_value, 1U, one, 1U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_value);
    TEST_ASSERT_EQUAL_UINT(1U, drawn);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 1U, &read_value, 1U, NULL, 0U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_value);
    TEST_ASSERT_EQUAL_UINT(0U, drawn);
    fsim_device_destroy(device);
}

/* With no value change allowed, the first read of the unstable byte decides every later read: the
 * value 1 gives 0xFF now and with no draw after. */
static void test_unstable_erase_byte_keeps_its_first_value_when_no_change_is_allowed(void)
{
    const uint32_t unstable_then_one[2] = {2U, 1U};
    uint8_t read_value = 0U;
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(0U, 1U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, pattern, sizeof(pattern)));
    interrupt_erase(device, 0U, BASE_ERASED);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 1U, &read_value, 1U, unstable_then_one, 2U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_value);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 1U, &read_value, 1U, NULL, 0U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_value);
    TEST_ASSERT_EQUAL_UINT(0U, drawn);
    fsim_device_destroy(device);
}

/* A program over byte 1 is its first access. The outcome 1 keeps 0xA5; the sector is weak, so the
 * four eligible bits 0, 2, 5 and 7 of the program of 0x00 then draw in that order: 1 programmed
 * (bit 0 stays cleared), 0 unchanged (bit 2 is set), 1 programmed (bit 5 stays cleared), 2
 * unstable (bit 7 is set and marked). The byte holds 0x04 | 0x80 = 0x84 with the mark 0x80. */
static void test_program_over_a_deferred_erase_byte_draws_its_outcome_first(void)
{
    const uint8_t zero = 0x00U;
    const uint32_t outcome_then_bits[5] = {1U, 1U, 0U, 1U, 2U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_interrupted_erase(1U, 1U, BASE_ERASED);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          program_bytes(device, 1U, &zero, 1U, outcome_then_bits, 5U, &drawn));
    TEST_ASSERT_EQUAL_UINT(5U, drawn);
    expect_byte(device, 1U, 0x84U, 0x80U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    fsim_device_destroy(device);
}

/* A second torn erase of the sector resolves its deferred bytes first, with the device driver:
 * the bound 3 lets byte 0 take the base (0x00, unchanged base), byte 1 the other result (0xFF) and
 * byte 3 the base (0x0F). The second erase draws the erased base, so the bytes 0 and 3, which are
 * not 0xFF, are deferred again with the erased base, and byte 1 is 0xFF. Three values are drawn
 * from the device driver. */
static void test_second_interrupted_erase_resolves_the_deferred_bytes_first(void)
{
    const uint32_t outcomes[3] = {0U, 1U, 0U};
    const uint32_t torn_values[1] = {BASE_ERASED};
    struct fsim_stats stats = {0U, 0U};
    const uint32_t *recorded = NULL;
    size_t recorded_count = 0U;
    struct fsim_device *device = create_with_interrupted_erase(1U, 3U, BASE_UNCHANGED);
    struct choice_driver *choices = create_replay(outcomes, 3U);
    struct choice_driver *torn_choices = create_replay(torn_values, 1U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_torn_erase(device, stats.operation_count + 1U, 0U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(choices, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(3U, recorded_count);
    expect_byte(device, 0U, 0x00U, 0x00U, 0xFFU, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_ERASED);
    expect_byte(device, 1U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    expect_byte(device, 3U, 0x0FU, 0x00U, 0xF0U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_ERASED);
    choice_driver_destroy(choices);
    choice_driver_destroy(torn_choices);
    fsim_device_destroy(device);
}

/* A complete erase of sector 0 sets every byte to 0xFF, clears the deferred bytes and their bases
 * and draws nothing: it needs no driver. */
static void test_complete_erase_clears_the_interrupted_erase_without_a_draw(void)
{
    struct fsim_device *device = create_with_interrupted_erase(1U, 1U, BASE_ERASED);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    for (size_t address = 0U; address < 5U; ++address) {
        expect_byte(device, address, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE,
                    FSIM_ERASE_BASE_NONE);
    }
    fsim_device_destroy(device);
}

/* The sector is weak after the interrupted erase: a program of 0x00 over the erased byte 2 needs a
 * driver, and returns CHOICE_ERROR without one. After a complete erase the same program succeeds
 * with no driver. */
static void test_sector_stays_weak_after_an_interrupted_erase_until_a_complete_erase(void)
{
    const uint8_t zero = 0x00U;
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_interrupted_erase(1U, 1U, BASE_ERASED);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR,
                          program_bytes(device, 2U, &zero, 1U, NULL, 0U, &drawn));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_bytes(device, 2U, &zero, 1U, NULL, 0U, &drawn));
    expect_byte(device, 2U, 0x00U, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    fsim_device_destroy(device);
}

/* A base of 2 is out of its bound of 2: the erase returns CHOICE_ERROR and changes nothing, so the
 * sector is not weak and the pattern bytes are not deferred. */
static void test_interrupted_erase_with_a_base_out_of_range_changes_nothing(void)
{
    const uint32_t out_of_range[1] = {2U};
    const uint8_t zero = 0x00U;
    struct choice_driver *torn_choices = create_replay(out_of_range, 1U);
    struct fsim_stats stats = {0U, 0U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(1U, 1U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, pattern, sizeof(pattern)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_torn_erase(device, stats.operation_count + 1U, 0U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_erase_sector(device, 0U));
    choice_driver_destroy(torn_choices);
    expect_byte(device, 0U, 0x00U, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    expect_byte(device, 1U, 0xA5U, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_bytes(device, 2U, &zero, 1U, NULL, 0U, &drawn));
    fsim_device_destroy(device);
}

/* With the bound 2, byte 3 takes the other outcome first (one deviation, 0x0F). A read of byte 0
 * then draws the unstable outcome, which is the second deviation, and the value 5, which is out of
 * range for the value draw. The read is refused after one value is recorded, and gives back byte 0,
 * its base and its deviation, so one deviation remains. A second read of bytes 0 and 1 with the
 * outcomes 1 and 1 then gives 0x00 for byte 0, which is the second deviation, and 0xFF for byte 1,
 * which takes the base with no draw: one value is drawn. */
static void test_refused_read_gives_back_the_deviation_and_the_bases(void)
{
    const uint32_t other_outcome[1] = {1U};
    const uint32_t unstable_then_out_of_range[2] = {2U, 5U};
    uint8_t read_values[2] = {0xA5U, 0xA5U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_interrupted_erase(1U, 2U, BASE_ERASED);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 3U, read_values, 1U, other_outcome, 1U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0x0FU, read_values[0]);
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_CHOICE_ERROR,
        read_bytes(device, 0U, read_values, 1U, unstable_then_out_of_range, 2U, &drawn));
    TEST_ASSERT_EQUAL_UINT(1U, drawn);
    expect_byte(device, 0U, 0x00U, 0x00U, 0xFFU, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_ERASED);
    expect_byte(device, 1U, 0xA5U, 0x00U, 0x5AU, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_ERASED);
    expect_byte(device, 3U, 0x0FU, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 0U, read_values, 2U, other_outcome, 1U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0x00U, read_values[0]);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_values[1]);
    TEST_ASSERT_EQUAL_UINT(1U, drawn);
    fsim_device_destroy(device);
}

/* A program capture keeps the deviation count and the bases. With the bound 2 and the unchanged
 * base, byte 0 takes the other outcome (0xFF, one deviation), a program at byte 9 is captured, then
 * byte 1 takes the unstable outcome (two deviations). The restore gives back one deviation and the
 * deferred bytes 1 and 3 with their base. A read of bytes 1 to 3 then draws the other outcome for
 * byte 1 (0xFF), reads byte 2 (0xFF), and byte 3 takes the base (0x0F) with no draw, since the
 * second deviation is used: one value is drawn. */
static void test_program_capture_restores_the_deviation_count_and_the_bases(void)
{
    const uint32_t other_outcome[1] = {1U};
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    const uint8_t request = 0x00U;
    uint8_t read_values[3] = {0U, 0U, 0U};
    size_t drawn = SIZE_MAX;
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = create_with_interrupted_erase(1U, 2U, BASE_UNCHANGED);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 0U, read_values, 1U, other_outcome, 1U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_values[0]);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_program_capture(device, stats.operation_count + 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 9U, &request, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 1U, read_values, 1U, unstable_then_zero, 2U, &drawn));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_restore_program_capture(device));
    expect_byte(device, 1U, 0xA5U, 0x00U, 0x5AU, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_UNCHANGED);
    expect_byte(device, 3U, 0x0FU, 0x00U, 0xF0U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_UNCHANGED);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 1U, read_values, 3U, other_outcome, 1U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_values[0]);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_values[1]);
    TEST_ASSERT_EQUAL_HEX8(0x0FU, read_values[2]);
    TEST_ASSERT_EQUAL_UINT(1U, drawn);
    fsim_device_destroy(device);
}

/* Byte 4 is 0xFF with all eight bits unstable. The erased base completes the erase for a byte that
 * is already erased, so the marks are cleared. */
static void test_erased_base_clears_the_unstable_marks_of_a_byte_that_is_already_erased(void)
{
    struct fsim_device *device = create_device(1U, 1U);

    make_unstable_byte(device, 4U, 0xFFU);
    interrupt_erase(device, 0U, BASE_ERASED);
    expect_byte(device, 4U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    fsim_device_destroy(device);
}

/* The unchanged base keeps the marks of that byte, and forgets its last read value. */
static void test_unchanged_base_keeps_the_unstable_marks_of_a_byte_that_is_already_erased(void)
{
    struct fsim_device *device = create_device(1U, 1U);

    make_unstable_byte(device, 4U, 0xFFU);
    interrupt_erase(device, 0U, BASE_UNCHANGED);
    expect_byte(device, 4U, 0xFFU, 0xFFU, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    fsim_device_destroy(device);
}

/* Byte 5 is 0xA5 with its bits 0, 2, 5 and 7 unstable. After an interrupted erase with the erased
 * base, the first read draws the outcome 0, the base: the byte becomes 0xFF and its marks are
 * cleared, so the read draws no value. */
static void test_erased_result_clears_the_unstable_marks_of_a_deferred_byte(void)
{
    const uint32_t base_outcome[1] = {0U};
    uint8_t read_value = 0U;
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(1U, 1U);

    make_unstable_byte(device, 5U, 0xA5U);
    interrupt_erase(device, 0U, BASE_ERASED);
    expect_byte(device, 5U, 0xA5U, 0xA5U, 0x5AU, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_ERASED);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 5U, &read_value, 1U, base_outcome, 1U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_value);
    TEST_ASSERT_EQUAL_UINT(1U, drawn);
    expect_byte(device, 5U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    fsim_device_destroy(device);
}

/* With the outcome 1, the other result, the byte keeps 0xA5 and its marks, so the read then draws
 * a value, 1, which reads 0xA5 | 0xA5 = 0xA5. */
static void test_unchanged_result_keeps_the_unstable_marks_of_a_deferred_byte(void)
{
    const uint32_t other_then_one[2] = {1U, 1U};
    uint8_t read_value = 0U;
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(1U, 1U);

    make_unstable_byte(device, 5U, 0xA5U);
    interrupt_erase(device, 0U, BASE_ERASED);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 5U, &read_value, 1U, other_then_one, 2U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xA5U, read_value);
    TEST_ASSERT_EQUAL_UINT(2U, drawn);
    expect_byte(device, 5U, 0xA5U, 0xA5U, 0x00U, FSIM_LAST_READ_ONE, FSIM_ERASE_BASE_NONE);
    fsim_device_destroy(device);
}

/* The model of the state digest of a 32-byte device that has no value change, no mixed byte and is
 * not interrupted, and resolves erases: FNV-1a over the stored bytes, the unstable masks, the
 * deferred masks and the last read values of every byte, the flags of the two sectors, four zero
 * bytes of value changes, the base of every byte, the four bytes of the deviation count, and a
 * zero interrupted byte. */
static uint64_t digest_model(const struct fsim_device *device, uint8_t first_sector_flag,
                             uint32_t deviation_count)
{
    enum { SIZE_BYTES = 32, FIELD_COUNT = 4 };
    uint8_t bytes[(FIELD_COUNT * SIZE_BYTES) + 2U + 4U + SIZE_BYTES + 4U + 1U] = {0U};
    size_t length = 0U;
    uint64_t digest = UINT64_C(0xCBF29CE484222325);

    for (size_t field = 0U; field < FIELD_COUNT; ++field) {
        for (size_t address = 0U; address < SIZE_BYTES; ++address) {
            struct fsim_byte_state state;
            TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                                  fsim_device_get_byte_state(device, address, &state));
            const uint8_t values[FIELD_COUNT] = {state.stored_value, state.unstable_mask,
                                                 state.deferred_mask, (uint8_t)state.last_read};
            bytes[length++] = values[field];
        }
    }
    bytes[length++] = first_sector_flag;
    bytes[length++] = 0U;
    length += 4U;
    for (size_t address = 0U; address < SIZE_BYTES; ++address) {
        enum fsim_erase_base base = FSIM_ERASE_BASE_NONE;
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_erase_base(device, address, &base));
        bytes[length++] = (uint8_t)base;
    }
    for (size_t index = 0U; index < 4U; ++index) {
        bytes[length++] = (uint8_t)(deviation_count >> (8U * index));
    }
    length += 1U;
    for (size_t index = 0U; index < length; ++index) {
        digest ^= bytes[index];
        digest *= UINT64_C(0x100000001B3);
    }
    return digest;
}

static void expect_digest(const struct fsim_device *device, uint32_t deviation_count)
{
    uint64_t digest = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device, &digest));
    TEST_ASSERT_EQUAL_HEX64(digest_model(device, 1U, deviation_count), digest);
}

/* The digests of two devices that differ only in the base, erased and unchanged, are the digests
 * of the model, which holds the base of every byte, so they are not equal. */
static void test_state_digest_covers_the_base(void)
{
    struct fsim_device *erased = create_with_interrupted_erase(1U, 1U, BASE_ERASED);
    struct fsim_device *unchanged = create_with_interrupted_erase(1U, 1U, BASE_UNCHANGED);

    expect_digest(erased, 0U);
    expect_digest(unchanged, 0U);
    fsim_device_destroy(unchanged);
    fsim_device_destroy(erased);
}

/* The digests of two devices that differ only in the old value of byte 1 (0xA5 and 0xA4) are the
 * digests of the model, which holds the stored bytes and the deferred masks. */
static void test_state_digest_covers_an_old_value(void)
{
    struct fsim_device *first = create_with_interrupted_erase(1U, 1U, BASE_ERASED);
    struct fsim_device *second = create_device(1U, 1U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_program(second, 0U, pattern_with_one_old_value_changed,
                                       sizeof(pattern_with_one_old_value_changed)));
    interrupt_erase(second, 0U, BASE_ERASED);
    expect_digest(first, 0U);
    expect_digest(second, 0U);
    fsim_device_destroy(second);
    fsim_device_destroy(first);
}

/* Two devices end with the bytes 0 to 3 resolved and stored at 0x00, 0xA5, 0xFF and 0x0F, with no
 * base left: with the unchanged base each outcome 0 is the base, so no deviation, and with the
 * erased base each outcome 1 is the other result, which is the old value again, so three
 * deviations. They differ only in the deviation count, 0 and 3, and their digests are the digests
 * of the model with that count. */
static void test_state_digest_covers_the_deviation_count(void)
{
    const uint32_t base_outcomes[3] = {0U, 0U, 0U};
    const uint32_t other_outcomes[3] = {1U, 1U, 1U};
    uint8_t read_values[4] = {0U, 0U, 0U, 0U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *no_deviation = create_with_interrupted_erase(1U, 3U, BASE_UNCHANGED);
    struct fsim_device *three_deviations = create_with_interrupted_erase(1U, 3U, BASE_ERASED);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(no_deviation, 0U, read_values, 4U, base_outcomes, 3U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0x0FU, read_values[3]);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_bytes(three_deviations, 0U, read_values, 4U,
                                                     other_outcomes, 3U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0x0FU, read_values[3]);
    expect_digest(no_deviation, 0U);
    expect_digest(three_deviations, 3U);
    fsim_device_destroy(three_deviations);
    fsim_device_destroy(no_deviation);
}

/* A profile whose erase starts with a pre-program step cannot resolve erases: the status is
 * UNSUPPORTED_PROFILE, and the device keeps the per-bit torn erase. */
static void test_a_profile_with_a_pre_program_erase_refuses_the_resolution(void)
{
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_create(&two_sectors, &fsim_profile_pre_programming_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_UNSUPPORTED_PROFILE,
                          fsim_device_resolve_erases_at_first_access(device, 1U));
    fsim_device_destroy(device);
}

static void test_the_setter_refuses_a_null_device(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_resolve_erases_at_first_access(NULL, 1U));
}

/* A device that does not resolve at first access refuses the resolution of erases, whatever the
 * bound. */
static void test_the_setter_refuses_a_device_that_does_not_resolve_at_first_access(void)
{
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&two_sectors, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_resolve_erases_at_first_access(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_resolve_erases_at_first_access(device, 1U));
    fsim_device_destroy(device);
}

/* A device that has run an operation refuses the resolution of erases and keeps the per-bit torn
 * erase: the 128 bits of sector 0 draw unchanged (1), so every byte keeps its old value and
 * nothing is deferred or has a base. */
static void test_the_setter_refuses_a_used_device_and_keeps_the_per_bit_erase(void)
{
    uint32_t unchanged_bits[128];
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = NULL;

    for (size_t index = 0U; index < 128U; ++index) {
        unchanged_bits[index] = 1U;
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&two_sectors, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, pattern, sizeof(pattern)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_resolve_erases_at_first_access(device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    struct choice_driver *torn_choices = create_replay(unchanged_bits, 128U);
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_torn_erase(device, stats.operation_count + 1U, 0U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, 0U));
    choice_driver_destroy(torn_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    expect_byte(device, 0U, 0x00U, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    expect_byte(device, 1U, 0xA5U, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    fsim_device_destroy(device);
}

/* A resolving device accepts the bounds 0, 1 and the largest value, and keeps the last one: after
 * 1, the largest value and 0, byte 1 takes the base without a draw. */
static void test_the_setter_accepts_zero_one_and_the_largest_bound_and_keeps_the_last(void)
{
    uint8_t read_value = 0U;
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(1U, 0U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_erases_at_first_access(device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_resolve_erases_at_first_access(device, UINT32_MAX));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_erases_at_first_access(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, pattern, sizeof(pattern)));
    interrupt_erase(device, 0U, BASE_ERASED);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 1U, &read_value, 1U, NULL, 0U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_value);
    TEST_ASSERT_EQUAL_UINT(0U, drawn);
    fsim_device_destroy(device);
}

/* The image save refuses the device, as it refuses every device that resolves at first access. */
static void test_the_image_save_refuses_a_device_that_resolves_erases(void)
{
    struct fsim_device *device = create_device(1U, 1U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_save_image(device, "erase-resolution-unused.img"));
    fsim_device_destroy(device);
}

/* The base query refuses NULL inputs and an address past the device, and leaves its output as it
 * was. */
static void test_the_base_query_refuses_null_inputs_and_an_address_past_the_device(void)
{
    enum fsim_erase_base base = FSIM_ERASE_BASE_UNCHANGED;
    struct fsim_device *device = create_device(1U, 1U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_get_erase_base(NULL, 0U, &base));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_get_erase_base(device, 0U, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE, fsim_device_get_erase_base(device, 32U, &base));
    TEST_ASSERT_EQUAL_INT(FSIM_ERASE_BASE_UNCHANGED, base);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_erase_base(device, 31U, &base));
    TEST_ASSERT_EQUAL_INT(FSIM_ERASE_BASE_NONE, base);
    fsim_device_destroy(device);
}

/* A failed erase of a worn sector keeps the per-bit states of the torn-erase row, with the draws
 * of the device driver: the sector is worn after its first erase, its program draws the end-of-life
 * choice 0 and completes, and the second erase draws the choice 1, which fails it, then the 128
 * bits draw unchanged, so every byte keeps its old value, with nothing deferred and no base. The
 * status is OPERATION_FAILED. */
static void test_failed_erase_keeps_the_per_bit_states_when_erases_are_resolved(void)
{
    const uint32_t program_completes[1] = {0U};
    uint32_t failed_then_unchanged_bits[129];
    struct fsim_profile worn_profile = fsim_profile_generic_nor;
    struct fsim_device *device = NULL;
    size_t drawn = SIZE_MAX;

    worn_profile.endurance_erases = 1U;
    for (size_t index = 0U; index < 129U; ++index) {
        failed_then_unchanged_bits[index] = 1U;
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_create(&two_sectors, &worn_profile, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_erases_at_first_access(device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, program_bytes(device, 0U, pattern, sizeof(pattern),
                                                        program_completes, 1U, &drawn));
    struct choice_driver *choices = create_replay(failed_then_unchanged_bits, 129U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OPERATION_FAILED, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    choice_driver_destroy(choices);
    expect_byte(device, 0U, 0x00U, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    expect_byte(device, 1U, 0xA5U, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    expect_byte(device, 3U, 0x0FU, 0x00U, 0x00U, FSIM_LAST_READ_NONE, FSIM_ERASE_BASE_NONE);
    fsim_device_destroy(device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_interrupted_erase_with_the_erased_base_defers_each_byte_that_is_not_erased);
    RUN_TEST(test_interrupted_erase_with_the_unchanged_base_defers_each_byte_that_is_not_erased);
    RUN_TEST(test_erased_base_first_read_with_the_base_outcome_erases_the_byte);
    RUN_TEST(test_erased_base_first_read_with_the_other_outcome_keeps_the_old_value);
    RUN_TEST(test_erased_base_first_read_with_the_unstable_outcome_reads_zero);
    RUN_TEST(test_erased_base_first_read_with_the_unstable_outcome_reads_one);
    RUN_TEST(test_unchanged_base_first_read_with_the_base_outcome_keeps_the_old_value);
    RUN_TEST(test_unchanged_base_first_read_with_the_other_outcome_erases_the_byte);
    RUN_TEST(test_unstable_outcome_marks_the_bits_that_differ_from_the_erased_value);
    RUN_TEST(test_first_read_of_an_erased_byte_draws_nothing);
    RUN_TEST(test_bound_zero_takes_the_erased_base_without_a_draw);
    RUN_TEST(test_bound_zero_takes_the_unchanged_base_without_a_draw);
    RUN_TEST(test_bound_of_one_lets_only_the_first_deviation_draw);
    RUN_TEST(test_the_base_outcome_does_not_use_the_bound);
    RUN_TEST(test_bound_of_two_lets_two_deviations_draw);
    RUN_TEST(test_outcome_draw_one_past_its_bound_is_refused);
    RUN_TEST(test_unstable_erase_byte_follows_the_value_change_bound);
    RUN_TEST(test_unstable_erase_byte_keeps_its_first_value_when_no_change_is_allowed);
    RUN_TEST(test_program_over_a_deferred_erase_byte_draws_its_outcome_first);
    RUN_TEST(test_second_interrupted_erase_resolves_the_deferred_bytes_first);
    RUN_TEST(test_complete_erase_clears_the_interrupted_erase_without_a_draw);
    RUN_TEST(test_sector_stays_weak_after_an_interrupted_erase_until_a_complete_erase);
    RUN_TEST(test_interrupted_erase_with_a_base_out_of_range_changes_nothing);
    RUN_TEST(test_refused_read_gives_back_the_deviation_and_the_bases);
    RUN_TEST(test_program_capture_restores_the_deviation_count_and_the_bases);
    RUN_TEST(test_erased_base_clears_the_unstable_marks_of_a_byte_that_is_already_erased);
    RUN_TEST(test_unchanged_base_keeps_the_unstable_marks_of_a_byte_that_is_already_erased);
    RUN_TEST(test_erased_result_clears_the_unstable_marks_of_a_deferred_byte);
    RUN_TEST(test_unchanged_result_keeps_the_unstable_marks_of_a_deferred_byte);
    RUN_TEST(test_state_digest_covers_the_base);
    RUN_TEST(test_state_digest_covers_an_old_value);
    RUN_TEST(test_state_digest_covers_the_deviation_count);
    RUN_TEST(test_a_profile_with_a_pre_program_erase_refuses_the_resolution);
    RUN_TEST(test_the_setter_refuses_a_null_device);
    RUN_TEST(test_the_setter_refuses_a_device_that_does_not_resolve_at_first_access);
    RUN_TEST(test_the_setter_refuses_a_used_device_and_keeps_the_per_bit_erase);
    RUN_TEST(test_the_setter_accepts_zero_one_and_the_largest_bound_and_keeps_the_last);
    RUN_TEST(test_the_image_save_refuses_a_device_that_resolves_erases);
    RUN_TEST(test_the_base_query_refuses_null_inputs_and_an_address_past_the_device);
    RUN_TEST(test_failed_erase_keeps_the_per_bit_states_when_erases_are_resolved);
    return UNITY_END();
}
