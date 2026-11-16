#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "unity.h"

/* Held reads. The devices resolve at first access, with a bound of value changes. With the option
 * of fsim_device_hold_reads_until_released, a byte that has a last read value keeps it, with no
 * draw, until fsim_device_release_held_reads; after a release its next read draws again, and the
 * value-change bound still applies. A byte that no read has covered draws as usual. The byte in
 * most tests is byte 3 of a device with two sectors of 16 bytes: a torn program of 0x00 over 0xFF
 * with no completed unit defers all eight bits, and the first read draws the state 2, unstable,
 * then a value. The byte then holds 0xFF with the unstable mask 0xFF, and the value 0 reads 0x00
 * and the value 1 reads 0xFF.
 * fsim_device_hold_reads_until_released returns INVALID_ARGUMENT for a NULL device, a device that
 * has run an operation and a device that does not resolve at first access;
 * fsim_device_release_held_reads returns INVALID_ARGUMENT for a NULL device. Neither has another
 * status. */

static const struct fsim_geometry two_sectors = {16U, 2U, 1U, 1U};
static const uint32_t no_unit_completed[1] = {0U};

void setUp(void)
{
}

void tearDown(void)
{
}

static struct fsim_device *create_device(uint32_t max_value_changes, bool hold)
{
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&two_sectors, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_resolve_at_first_access(device, max_value_changes));
    if (hold) {
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_hold_reads_until_released(device));
    }
    return device;
}

static struct choice_driver *create_replay(const uint32_t *values, size_t value_count)
{
    struct choice_driver *driver = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(values, value_count, &driver));
    return driver;
}

/* Interrupts a program of 0x00 over the erased byte at `address` before its unit completes, and
 * reopens the device, so that its eight bits are deferred. */
static void defer_byte(struct fsim_device *device, size_t address)
{
    const uint8_t zero = 0x00U;
    struct choice_driver *torn_choices = create_replay(no_unit_completed, 1U);
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              device, stats.operation_count + 1U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, address, &zero, 1U));
    choice_driver_destroy(torn_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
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

/* Reads one byte and checks its status, its value and the number of values drawn. */
static void expect_read(struct fsim_device *device, size_t address, const uint32_t *values,
                        size_t value_count, enum fsim_status expected_status,
                        uint8_t expected_value, size_t expected_drawn)
{
    uint8_t read_value = 0xA5U;
    size_t drawn = SIZE_MAX;

    TEST_ASSERT_EQUAL_INT(
        expected_status, read_bytes(device, address, &read_value, 1U, values, value_count, &drawn));
    TEST_ASSERT_EQUAL_HEX8(expected_value, read_value);
    TEST_ASSERT_EQUAL_UINT(expected_drawn, drawn);
}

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

/* The first read of byte 3 draws the state 2 and the value 0 and reads 0x00. The second read has
 * no driver and still reads 0x00, so it draws nothing; so does the third. */
static void test_a_byte_read_twice_before_a_release_draws_once(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    struct fsim_device *device = create_device(1U, true);

    defer_byte(device, 3U);
    expect_read(device, 3U, unstable_then_zero, 2U, FSIM_STATUS_OK, 0x00U, 2U);
    expect_read(device, 3U, NULL, 0U, FSIM_STATUS_OK, 0x00U, 0U);
    expect_read(device, 3U, NULL, 0U, FSIM_STATUS_OK, 0x00U, 0U);
    fsim_device_destroy(device);
}

/* Without the option the second read draws again: with no driver it returns CHOICE_ERROR. */
static void test_without_the_option_a_second_read_needs_a_draw(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    struct fsim_device *device = create_device(1U, false);

    defer_byte(device, 3U);
    expect_read(device, 3U, unstable_then_zero, 2U, FSIM_STATUS_OK, 0x00U, 2U);
    expect_read(device, 3U, NULL, 0U, FSIM_STATUS_CHOICE_ERROR, 0xA5U, 0U);
    fsim_device_destroy(device);
}

/* After a release the next read draws: the value 1 reads 0xFF, which differs from the last value,
 * so it is a value change; the byte is held again, so the next read draws nothing. */
static void test_a_read_after_a_release_draws_again_and_holds_again(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    const uint32_t one[1] = {1U};
    struct fsim_device *device = create_device(1U, true);

    defer_byte(device, 3U);
    expect_read(device, 3U, unstable_then_zero, 2U, FSIM_STATUS_OK, 0x00U, 2U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_release_held_reads(device));
    expect_read(device, 3U, one, 1U, FSIM_STATUS_OK, 0xFFU, 1U);
    expect_byte(device, 3U, 0xFFU, 0xFFU, 0x00U, FSIM_LAST_READ_ONE);
    expect_read(device, 3U, NULL, 0U, FSIM_STATUS_OK, 0xFFU, 0U);
    fsim_device_destroy(device);
}

/* With one value change allowed, the change after the first release reaches the bound, so a read
 * after the second release keeps its value with no draw. */
static void test_the_value_change_bound_still_counts_after_a_release(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    const uint32_t one[1] = {1U};
    struct fsim_device *device = create_device(1U, true);

    defer_byte(device, 3U);
    expect_read(device, 3U, unstable_then_zero, 2U, FSIM_STATUS_OK, 0x00U, 2U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_release_held_reads(device));
    expect_read(device, 3U, one, 1U, FSIM_STATUS_OK, 0xFFU, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_release_held_reads(device));
    expect_read(device, 3U, NULL, 0U, FSIM_STATUS_OK, 0xFFU, 0U);
    fsim_device_destroy(device);
}

/* With two value changes allowed, the read after the second release still draws: the value 0 reads
 * 0x00, the second change, and the read after the third release keeps it with no draw. */
static void test_a_second_value_change_is_drawn_after_a_second_release(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    const uint32_t one[1] = {1U};
    const uint32_t zero[1] = {0U};
    struct fsim_device *device = create_device(2U, true);

    defer_byte(device, 3U);
    expect_read(device, 3U, unstable_then_zero, 2U, FSIM_STATUS_OK, 0x00U, 2U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_release_held_reads(device));
    expect_read(device, 3U, one, 1U, FSIM_STATUS_OK, 0xFFU, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_release_held_reads(device));
    expect_read(device, 3U, zero, 1U, FSIM_STATUS_OK, 0x00U, 1U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_release_held_reads(device));
    expect_read(device, 3U, NULL, 0U, FSIM_STATUS_OK, 0x00U, 0U);
    fsim_device_destroy(device);
}

/* A release changes only the holds: the byte keeps its stored value, its mask and its last value.
 */
static void test_a_release_keeps_the_byte_and_its_last_value(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    struct fsim_device *device = create_device(1U, true);

    defer_byte(device, 3U);
    expect_read(device, 3U, unstable_then_zero, 2U, FSIM_STATUS_OK, 0x00U, 2U);
    expect_byte(device, 3U, 0xFFU, 0xFFU, 0x00U, FSIM_LAST_READ_ZERO);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_release_held_reads(device));
    expect_byte(device, 3U, 0xFFU, 0xFFU, 0x00U, FSIM_LAST_READ_ZERO);
    fsim_device_destroy(device);
}

/* A release on a device without the option is accepted and changes nothing: the second read still
 * needs a draw. */
static void test_a_release_without_the_option_changes_nothing(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    struct fsim_device *device = create_device(1U, false);

    defer_byte(device, 3U);
    expect_read(device, 3U, unstable_then_zero, 2U, FSIM_STATUS_OK, 0x00U, 2U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_release_held_reads(device));
    expect_read(device, 3U, NULL, 0U, FSIM_STATUS_CHOICE_ERROR, 0xA5U, 0U);
    fsim_device_destroy(device);
}

static void test_a_release_refuses_a_null_device(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_release_held_reads(NULL));
}

static void test_the_option_refuses_a_null_device(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_hold_reads_until_released(NULL));
}

static void test_the_option_refuses_a_device_that_does_not_resolve_at_first_access(void)
{
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&two_sectors, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_hold_reads_until_released(device));
    fsim_device_destroy(device);
}

/* A device that has run an operation refuses the option and keeps reads unheld: the second read
 * needs a draw. */
static void test_the_option_refuses_a_used_device_and_keeps_reads_unheld(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    const uint8_t value = 0xFFU;
    struct fsim_device *device = create_device(1U, false);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, &value, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_hold_reads_until_released(device));
    defer_byte(device, 3U);
    expect_read(device, 3U, unstable_then_zero, 2U, FSIM_STATUS_OK, 0x00U, 2U);
    expect_read(device, 3U, NULL, 0U, FSIM_STATUS_CHOICE_ERROR, 0xA5U, 0U);
    fsim_device_destroy(device);
}

/* A read that fails on a later draw gives back the holds it set. Byte 3 is read and held, then
 * released. A read of bytes 3 and 4 draws the value 1 for byte 3, which holds it again, and the
 * value 5 for the state of byte 4, which is out of range. The read is refused after one value is
 * recorded, and byte 3 is not held any more, so a read of it with no driver needs a draw. */
static void test_a_refused_read_gives_back_the_holds_it_set(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    const uint32_t one_then_out_of_range[2] = {1U, 5U};
    uint8_t read_values[2] = {0xA5U, 0xA5U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(2U, true);

    defer_byte(device, 3U);
    defer_byte(device, 4U);
    expect_read(device, 3U, unstable_then_zero, 2U, FSIM_STATUS_OK, 0x00U, 2U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_release_held_reads(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, read_bytes(device, 3U, read_values, 2U,
                                                               one_then_out_of_range, 2U, &drawn));
    TEST_ASSERT_EQUAL_UINT(1U, drawn);
    expect_byte(device, 3U, 0xFFU, 0xFFU, 0x00U, FSIM_LAST_READ_ZERO);
    expect_read(device, 3U, NULL, 0U, FSIM_STATUS_CHOICE_ERROR, 0xA5U, 0U);
    fsim_device_destroy(device);
}

/* A program capture keeps the holds. Byte 3 is read and held, a program at byte 9 is captured, the
 * holds are released, and the restore gives the held byte back: a read with no driver reads 0x00.
 */
static void test_a_program_capture_restores_the_holds(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    const uint8_t request = 0x00U;
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = create_device(1U, true);

    defer_byte(device, 3U);
    expect_read(device, 3U, unstable_then_zero, 2U, FSIM_STATUS_OK, 0x00U, 2U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_program_capture(device, stats.operation_count + 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 9U, &request, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_release_held_reads(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_restore_program_capture(device));
    expect_read(device, 3U, NULL, 0U, FSIM_STATUS_OK, 0x00U, 0U);
    fsim_device_destroy(device);
}

/* The model of the state digest of a 32-byte device that holds reads and has no value change, no
 * mixed byte and no weak sector, and is not interrupted: FNV-1a over the stored bytes, the unstable
 * masks, the deferred masks and the last read values of every byte, two zero sector flags, four
 * zero bytes of value changes, the hold of every byte, and a zero interrupted byte. `held_address`
 * is the one byte that is held, or 32 for none. */
static uint64_t digest_model(const struct fsim_device *device, size_t held_address)
{
    enum { SIZE_BYTES = 32, FIELD_COUNT = 4 };
    uint8_t bytes[(FIELD_COUNT * SIZE_BYTES) + 2U + 4U + SIZE_BYTES + 1U] = {0U};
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
    length += 2U + 4U;
    for (size_t address = 0U; address < SIZE_BYTES; ++address) {
        bytes[length++] = address == held_address ? 1U : 0U;
    }
    length += 1U;
    for (size_t index = 0U; index < length; ++index) {
        digest ^= bytes[index];
        digest *= UINT64_C(0x100000001B3);
    }
    return digest;
}

static void expect_digest(const struct fsim_device *device, size_t held_address)
{
    uint64_t digest = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device, &digest));
    TEST_ASSERT_EQUAL_HEX64(digest_model(device, held_address), digest);
}

/* The digest of a device that holds reads covers the holds: with no byte read it is the model with
 * no hold, after a read of byte 3 it is the model with that hold, and after a release it is the
 * model with no hold again, over the same bytes. */
static void test_the_state_digest_covers_the_holds(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    struct fsim_device *device = create_device(1U, true);

    expect_digest(device, 32U);
    defer_byte(device, 3U);
    expect_read(device, 3U, unstable_then_zero, 2U, FSIM_STATUS_OK, 0x00U, 2U);
    expect_digest(device, 3U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_release_held_reads(device));
    expect_digest(device, 32U);
    fsim_device_destroy(device);
}

/* Settling the byte stores its unstable bits and forgets its last value, and with it the hold:
 * the digest is the model with no hold over the settled byte. The last value 0 sets the unstable
 * bits to 1, so the byte is 0xFF with no mark. */
static void test_settling_a_byte_clears_its_hold(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    size_t settled_count = 0U;
    struct fsim_device *device = create_device(1U, true);

    defer_byte(device, 3U);
    expect_read(device, 3U, unstable_then_zero, 2U, FSIM_STATUS_OK, 0x00U, 2U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_settle_read_unstable_bytes(device, &settled_count));
    TEST_ASSERT_EQUAL_UINT(1U, settled_count);
    expect_byte(device, 3U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    expect_digest(device, 32U);
    fsim_device_destroy(device);
}

/* A complete erase of the sector forgets the last values and the holds of its bytes: the digest is
 * the model with no hold over the erased sector. */
static void test_a_complete_erase_clears_the_holds(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    struct fsim_device *device = create_device(1U, true);

    defer_byte(device, 3U);
    expect_read(device, 3U, unstable_then_zero, 2U, FSIM_STATUS_OK, 0x00U, 2U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    expect_byte(device, 3U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    expect_digest(device, 32U);
    fsim_device_destroy(device);
}

/* An unstable byte of an interrupted erase is held too. The device resolves erases with the bound
 * 1; byte 1 holds 0xA5, and a torn erase with the erased base defers it with the bits 0x5A. Its
 * first read draws the outcome 2, unstable, and the value 0, and reads 0xA5. A second read with no
 * driver reads 0xA5 with no draw; after a release the value 1 reads 0xFF. */
static void test_an_unstable_byte_of_an_interrupted_erase_is_held(void)
{
    const uint8_t old_value = 0xA5U;
    const uint32_t erased_base[1] = {0U};
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    const uint32_t one[1] = {1U};
    struct choice_driver *torn_choices = create_replay(erased_base, 1U);
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = create_device(1U, true);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_erases_at_first_access(device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 1U, &old_value, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_torn_erase(device, stats.operation_count + 1U, 0U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, 0U));
    choice_driver_destroy(torn_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    expect_read(device, 1U, unstable_then_zero, 2U, FSIM_STATUS_OK, 0xA5U, 2U);
    expect_read(device, 1U, NULL, 0U, FSIM_STATUS_OK, 0xA5U, 0U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_release_held_reads(device));
    expect_read(device, 1U, one, 1U, FSIM_STATUS_OK, 0xFFU, 1U);
    fsim_device_destroy(device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_byte_read_twice_before_a_release_draws_once);
    RUN_TEST(test_without_the_option_a_second_read_needs_a_draw);
    RUN_TEST(test_a_read_after_a_release_draws_again_and_holds_again);
    RUN_TEST(test_the_value_change_bound_still_counts_after_a_release);
    RUN_TEST(test_a_second_value_change_is_drawn_after_a_second_release);
    RUN_TEST(test_a_release_keeps_the_byte_and_its_last_value);
    RUN_TEST(test_a_release_without_the_option_changes_nothing);
    RUN_TEST(test_a_release_refuses_a_null_device);
    RUN_TEST(test_the_option_refuses_a_null_device);
    RUN_TEST(test_the_option_refuses_a_device_that_does_not_resolve_at_first_access);
    RUN_TEST(test_the_option_refuses_a_used_device_and_keeps_reads_unheld);
    RUN_TEST(test_a_refused_read_gives_back_the_holds_it_set);
    RUN_TEST(test_a_program_capture_restores_the_holds);
    RUN_TEST(test_the_state_digest_covers_the_holds);
    RUN_TEST(test_settling_a_byte_clears_its_hold);
    RUN_TEST(test_a_complete_erase_clears_the_holds);
    RUN_TEST(test_an_unstable_byte_of_an_interrupted_erase_is_held);
    return UNITY_END();
}
