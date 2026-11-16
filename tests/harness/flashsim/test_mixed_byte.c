#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "unity.h"

/* The mixed byte. The devices resolve at first access with a bound of one value change, and read
 * and program one byte at a time. A torn program of `requested` over a byte that holds `old` defers
 * the bits old & ~requested; a torn program of 0x00 over the erased 0xFF defers all eight. The
 * first access of the byte draws its state: 0 unchanged, 1 programmed, 2 unstable, and, while the
 * device has taken fewer mixed bytes than its bound and the byte has at least two deferred bits,
 * 3 mixed. A mixed byte draws one more value, v, below 2^n - 2 for n deferred bits. The draw v
 * selects the subset numbered v + 1 of the deferred bits, where bit i of the number stands for the
 * i-th lowest deferred bit; the selected bits are programmed (cleared), and the other deferred bits
 * keep their value. No bit of a mixed byte is unstable, so a read of it draws no value.
 * fsim_device_set_max_mixed_bytes returns INVALID_ARGUMENT for a NULL device, a device that has run
 * an operation and a bound above 0 on a device that does not resolve; it has no other status. */

static const struct fsim_geometry sixteen_byte_sectors = {16U, 2U, 1U, 1U};
static const struct fsim_geometry one_byte_sectors = {1U, 4U, 1U, 1U};
static const uint32_t no_unit_completed[1] = {0U};

void setUp(void)
{
}

void tearDown(void)
{
}

static struct fsim_device *create_device(const struct fsim_geometry *geometry,
                                         uint32_t max_mixed_bytes)
{
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_max_mixed_bytes(device, max_mixed_bytes));
    return device;
}

static struct choice_driver *create_replay(const uint32_t *values, size_t value_count)
{
    struct choice_driver *driver = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(values, value_count, &driver));
    return driver;
}

/* Interrupts a one-byte program of `requested` at `address` before its unit completes, and reopens
 * the device, so the bits that the program would clear are deferred. */
static void defer_byte(struct fsim_device *device, size_t address, uint8_t requested)
{
    struct choice_driver *torn_choices = create_replay(no_unit_completed, 1U);
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              device, stats.operation_count + 1U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, address, &requested, 1U));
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

/* Byte 3 holds `initial` and is deferred by a torn program of `requested`. A read of it with
 * `values` returns `expected` and leaves the byte settled at `expected`, with no unstable and no
 * deferred bit, after drawing every value. */
static void check_read_of_deferred_byte(uint32_t max_mixed_bytes, uint8_t initial,
                                        uint8_t requested, const uint32_t *values,
                                        size_t value_count, uint8_t expected)
{
    uint8_t read_value = 0U;
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(&sixteen_byte_sectors, max_mixed_bytes);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 3U, &initial, 1U));
    defer_byte(device, 3U, requested);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 3U, &read_value, 1U, values, value_count, &drawn));
    TEST_ASSERT_EQUAL_HEX8(expected, read_value);
    TEST_ASSERT_EQUAL_UINT(value_count, drawn);
    expect_byte(device, 3U, expected, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* Byte 3 holds `initial` and is deferred as above. A read of it with `values` is refused with
 * CHOICE_ERROR, because a value is out of its bound, after the driver has recorded `drawn_expected`
 * values, and the byte keeps `initial` and its deferred bits `deferred`. */
static void check_refused_read_of_deferred_byte(uint32_t max_mixed_bytes, uint8_t initial,
                                                uint8_t requested, const uint32_t *values,
                                                size_t value_count, size_t drawn_expected,
                                                uint8_t deferred)
{
    uint8_t read_value = 0xA5U;
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(&sixteen_byte_sectors, max_mixed_bytes);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 3U, &initial, 1U));
    defer_byte(device, 3U, requested);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR,
                          read_bytes(device, 3U, &read_value, 1U, values, value_count, &drawn));
    TEST_ASSERT_EQUAL_UINT(drawn_expected, drawn);
    TEST_ASSERT_EQUAL_HEX8(0xA5U, read_value);
    expect_byte(device, 3U, initial, 0x00U, deferred, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* Eight deferred bits (0xFF & ~0x00): the state 3, then the draw 0, which is the subset 1, the
 * lowest bit. Bit 0 is programmed: 0xFF & ~0x01 = 0xFE. */
static void
test_mixed_byte_of_eight_deferred_bits_programs_the_lowest_bit_for_the_first_subset(void)
{
    const uint32_t mixed_then_first[2] = {3U, 0U};

    check_read_of_deferred_byte(1U, 0xFFU, 0x00U, mixed_then_first, 2U, 0xFEU);
}

/* The draw 253 is the last subset, the number 254 = 11111110b: bits 1 to 7 are programmed, so only
 * bit 0 stays: 0xFF & ~0xFE = 0x01. */
static void
test_mixed_byte_of_eight_deferred_bits_keeps_only_the_lowest_bit_for_the_last_subset(void)
{
    const uint32_t mixed_then_last[2] = {3U, 253U};

    check_read_of_deferred_byte(1U, 0xFFU, 0x00U, mixed_then_last, 2U, 0x01U);
}

/* The subsets of eight bits are the 2^8 - 2 = 254 numbers 1 to 254, so the draw 254 is one past
 * them: the read is refused after the state draw, and the byte is deferred again. */
static void test_mixed_byte_of_eight_deferred_bits_refuses_the_draw_one_past_the_last_subset(void)
{
    const uint32_t mixed_then_past_last[2] = {3U, 254U};

    check_refused_read_of_deferred_byte(1U, 0xFFU, 0x00U, mixed_then_past_last, 2U, 1U, 0xFFU);
}

/* Two deferred bits (0xFF & ~0xFC = 0x03) have the subsets 1 and 2: the draw 0 programs bit 0
 * (0xFE), and the draw 1 programs bit 1 (0xFD). */
static void test_mixed_byte_of_two_deferred_bits_programs_the_lowest_bit_for_the_first_subset(void)
{
    const uint32_t mixed_then_first[2] = {3U, 0U};

    check_read_of_deferred_byte(1U, 0xFFU, 0xFCU, mixed_then_first, 2U, 0xFEU);
}

static void test_mixed_byte_of_two_deferred_bits_programs_the_higher_bit_for_the_last_subset(void)
{
    const uint32_t mixed_then_last[2] = {3U, 1U};

    check_read_of_deferred_byte(1U, 0xFFU, 0xFCU, mixed_then_last, 2U, 0xFDU);
}

/* Two bits have 2^2 - 2 = 2 subsets, so the draw 2 is one past them. */
static void test_mixed_byte_of_two_deferred_bits_refuses_the_draw_one_past_the_last_subset(void)
{
    const uint32_t mixed_then_past_last[2] = {3U, 2U};

    check_refused_read_of_deferred_byte(1U, 0xFFU, 0xFCU, mixed_then_past_last, 2U, 1U, 0x03U);
}

/* One deferred bit (0xFF & ~0xFE = 0x01) has no mixed outcome: the state draw is below 3, so the
 * state 3 is refused at the first draw, even with a bound of one and a subset value after it. */
static void test_byte_with_one_deferred_bit_has_no_mixed_outcome(void)
{
    const uint32_t mixed_then_first[2] = {3U, 0U};

    check_refused_read_of_deferred_byte(1U, 0xFFU, 0xFEU, mixed_then_first, 2U, 0U, 0x01U);
}

/* The other three states stay as they are for that byte: the state 1 programs the bit. */
static void test_byte_with_one_deferred_bit_still_draws_the_three_states(void)
{
    const uint32_t programmed[1] = {1U};

    check_read_of_deferred_byte(1U, 0xFFU, 0xFEU, programmed, 1U, 0xFEU);
}

/* With the bound 0 the draw is the one of today: the state 3 is refused at the first draw for a
 * byte with eight deferred bits, even with a subset value after it. */
static void test_bound_zero_refuses_the_mixed_state(void)
{
    const uint32_t mixed_then_first[2] = {3U, 0U};

    check_refused_read_of_deferred_byte(0U, 0xFFU, 0x00U, mixed_then_first, 2U, 0U, 0xFFU);
}

/* With the bound 0 the state 1 still programs all eight bits: 0xFF & ~0xFF = 0x00. */
static void test_bound_zero_keeps_the_three_states(void)
{
    const uint32_t programmed[1] = {1U};

    check_read_of_deferred_byte(0U, 0xFFU, 0x00U, programmed, 1U, 0x00U);
}

/* Byte 3 holds 0xA5 and a torn program of 0x00 defers 0xA5 & ~0x00 = 0xA5: bits 0, 2, 5 and 7, in
 * that order, so the number 1 stands for bit 0, 2 for bit 2, 4 for bit 5 and 8 for bit 7. There are
 * 2^4 - 2 = 14 subsets. The draw 0 is the number 1: bit 0 is programmed, 0xA5 & ~0x01 = 0xA4. */
static void test_mixed_byte_of_a_sparse_mask_programs_its_lowest_deferred_bit_first(void)
{
    const uint32_t mixed_then_first[2] = {3U, 0U};

    check_read_of_deferred_byte(1U, 0xA5U, 0x00U, mixed_then_first, 2U, 0xA4U);
}

/* The draw 1 is the number 2, the second deferred bit, which is bit 2: 0xA5 & ~0x04 = 0xA1. */
static void test_mixed_byte_of_a_sparse_mask_programs_its_second_deferred_bit_for_the_draw_one(void)
{
    const uint32_t mixed_then_second[2] = {3U, 1U};

    check_read_of_deferred_byte(1U, 0xA5U, 0x00U, mixed_then_second, 2U, 0xA1U);
}

/* The draw 12 is the number 13 = 1101b: the deferred bits 0, 5 and 7, so 0x01 | 0x20 | 0x80 =
 * 0xA1 is programmed, and 0xA5 & ~0xA1 = 0x04 stays. */
static void test_mixed_byte_of_a_sparse_mask_expands_the_number_over_the_deferred_bits(void)
{
    const uint32_t mixed_then_thirteenth[2] = {3U, 12U};

    check_read_of_deferred_byte(1U, 0xA5U, 0x00U, mixed_then_thirteenth, 2U, 0x04U);
}

/* The draw 13 is the last subset, the number 14 = 1110b: bits 2, 5 and 7, 0x04 | 0x20 | 0x80 =
 * 0xA4 programmed, so 0xA5 & ~0xA4 = 0x01 stays. */
static void
test_mixed_byte_of_a_sparse_mask_keeps_only_its_lowest_deferred_bit_for_the_last_subset(void)
{
    const uint32_t mixed_then_last[2] = {3U, 13U};

    check_read_of_deferred_byte(1U, 0xA5U, 0x00U, mixed_then_last, 2U, 0x01U);
}

/* Four bits have 14 subsets, so the draw 14 is one past them. */
static void test_mixed_byte_of_a_sparse_mask_refuses_the_draw_one_past_the_last_subset(void)
{
    const uint32_t mixed_then_past_last[2] = {3U, 14U};

    check_refused_read_of_deferred_byte(1U, 0xA5U, 0x00U, mixed_then_past_last, 2U, 1U, 0xA5U);
}

/* Bytes 3 and 4 hold 0xFF with all eight bits deferred, and one read covers both in increasing
 * address order. With the bound 1, byte 3 takes the mixed outcome with the subset 1 (0xFE) and so
 * uses the bound; byte 4 then draws its state below 3 and takes 1, programmed (0x00). */
static struct fsim_device *create_with_two_deferred_bytes(uint32_t max_mixed_bytes)
{
    struct fsim_device *device = create_device(&sixteen_byte_sectors, max_mixed_bytes);

    defer_byte(device, 3U, 0x00U);
    defer_byte(device, 4U, 0x00U);
    return device;
}

static void test_second_deferred_byte_draws_without_a_mixed_outcome_once_the_bound_is_used(void)
{
    const uint32_t mixed_first_then_programmed[3] = {3U, 0U, 1U};
    uint8_t read_values[2] = {0U, 0U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_two_deferred_bytes(1U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_bytes(device, 3U, read_values, 2U,
                                                     mixed_first_then_programmed, 3U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFEU, read_values[0]);
    TEST_ASSERT_EQUAL_HEX8(0x00U, read_values[1]);
    TEST_ASSERT_EQUAL_UINT(3U, drawn);
    fsim_device_destroy(device);
}

/* The same read with a mixed state for byte 4 refuses it, since the bound of one is used. The read
 * restores both bytes, including the count of mixed bytes: a second read, whose byte 3 takes the
 * mixed outcome again, is accepted. Byte 4 takes the state 0, unchanged, and stays 0xFF. */
static void test_refused_read_gives_back_the_mixed_byte_it_took(void)
{
    const uint32_t mixed_twice[4] = {3U, 0U, 3U, 0U};
    const uint32_t mixed_then_unchanged[3] = {3U, 0U, 0U};
    uint8_t read_values[2] = {0xA5U, 0xA5U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_two_deferred_bytes(1U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR,
                          read_bytes(device, 3U, read_values, 2U, mixed_twice, 4U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xA5U, read_values[0]);
    expect_byte(device, 3U, 0xFFU, 0x00U, 0xFFU, FSIM_LAST_READ_NONE);
    expect_byte(device, 4U, 0xFFU, 0x00U, 0xFFU, FSIM_LAST_READ_NONE);
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, read_bytes(device, 3U, read_values, 2U, mixed_then_unchanged, 3U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFEU, read_values[0]);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_values[1]);
    fsim_device_destroy(device);
}

/* A byte that draws unchanged does not take a mixed byte. Byte 3 takes the state 0 and byte 4 the
 * mixed outcome with the subset 1, with the bound of one. */
static void test_a_byte_that_stays_unchanged_leaves_the_bound_to_the_next_byte(void)
{
    const uint32_t unchanged_then_mixed[3] = {0U, 3U, 0U};
    uint8_t read_values[2] = {0U, 0U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_two_deferred_bytes(1U);

    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, read_bytes(device, 3U, read_values, 2U, unchanged_then_mixed, 3U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_values[0]);
    TEST_ASSERT_EQUAL_HEX8(0xFEU, read_values[1]);
    fsim_device_destroy(device);
}

/* With the bound 2, both bytes take the mixed outcome with the subset 1. */
static void test_a_bound_of_two_lets_two_bytes_take_the_mixed_outcome(void)
{
    const uint32_t mixed_twice[4] = {3U, 0U, 3U, 0U};
    uint8_t read_values[2] = {0U, 0U};
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_with_two_deferred_bytes(2U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 3U, read_values, 2U, mixed_twice, 4U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFEU, read_values[0]);
    TEST_ASSERT_EQUAL_HEX8(0xFEU, read_values[1]);
    TEST_ASSERT_EQUAL_UINT(4U, drawn);
    fsim_device_destroy(device);
}

/* A mixed byte has no unstable bit, so a later read draws nothing and, with no driver attached,
 * returns the same value. */
static void test_read_of_a_mixed_byte_draws_nothing(void)
{
    const uint32_t mixed_then_first[2] = {3U, 0U};
    uint8_t read_value = 0U;
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(&sixteen_byte_sectors, 1U);

    defer_byte(device, 3U, 0x00U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 3U, &read_value, 1U, mixed_then_first, 2U, &drawn));
    read_value = 0U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 3U, &read_value, 1U, NULL, 0U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFEU, read_value);
    fsim_device_destroy(device);
}

/* A program over a deferred byte resolves it first, with the same draw: the mixed outcome with the
 * subset 1 leaves 0xFE, and the program of 0x0F then stores 0xFE & 0x0F = 0x0E. The driver of the
 * device supplies the two values. */
static void test_program_over_a_deferred_byte_takes_the_mixed_outcome_first(void)
{
    const uint8_t requested = 0x0FU;
    const uint32_t mixed_then_first[2] = {3U, 0U};
    struct fsim_device *device = create_device(&sixteen_byte_sectors, 1U);
    struct choice_driver *choices = create_replay(mixed_then_first, 2U);

    defer_byte(device, 3U, 0x00U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 3U, &requested, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    expect_byte(device, 3U, 0x0EU, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    choice_driver_destroy(choices);
    fsim_device_destroy(device);
}

/* A torn erase of the sector of a deferred byte resolves it first, with the device's driver: byte 1
 * is a sector of its own, and takes the mixed outcome with the subset 1 (0xFE). The eight bits of
 * the torn erase all draw unchanged, so the byte keeps 0xFE. */
static void test_torn_erase_resolves_a_deferred_byte_with_the_mixed_outcome_first(void)
{
    const uint32_t mixed_then_first[2] = {3U, 0U};
    const uint32_t eight_bits_unchanged[8] = {1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U};
    struct fsim_device *device = create_device(&one_byte_sectors, 1U);
    struct choice_driver *choices = create_replay(mixed_then_first, 2U);
    struct choice_driver *torn_choices = create_replay(eight_bits_unchanged, 8U);
    struct fsim_stats stats = {0U, 0U};

    defer_byte(device, 1U, 0x00U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_torn_erase(device, stats.operation_count + 1U, 1U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_erase_sector(device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    expect_byte(device, 1U, 0xFEU, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    choice_driver_destroy(choices);
    choice_driver_destroy(torn_choices);
    fsim_device_destroy(device);
}

/* The model of the state digest of a device that has no weak sector, no value change and is not
 * interrupted: FNV-1a over the stored bytes, the unstable masks, the deferred masks and the last
 * read values of every byte, two zero flags, four zero bytes of value changes, the four bytes of
 * the mixed-byte count when it is not zero, and a zero interrupted byte. */
static uint64_t digest_model(const struct fsim_device *device, size_t size_bytes,
                             uint32_t mixed_byte_count)
{
    uint8_t bytes[(4U * 32U) + 2U + 4U + 4U + 1U] = {0U};
    size_t length = 0U;
    uint64_t digest = UINT64_C(0xCBF29CE484222325);

    TEST_ASSERT_EQUAL_UINT(32U, size_bytes);
    for (size_t field = 0U; field < 4U; ++field) {
        for (size_t address = 0U; address < size_bytes; ++address) {
            struct fsim_byte_state state;
            TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                                  fsim_device_get_byte_state(device, address, &state));
            const uint8_t values[4] = {state.stored_value, state.unstable_mask, state.deferred_mask,
                                       (uint8_t)state.last_read};
            bytes[length++] = values[field];
        }
    }
    length += 2U + 4U;
    for (size_t index = 0U; mixed_byte_count != 0U && index < 4U; ++index) {
        bytes[length++] = (uint8_t)(mixed_byte_count >> (8U * index));
    }
    length += 1U;
    for (size_t index = 0U; index < length; ++index) {
        digest ^= bytes[index];
        digest *= UINT64_C(0x100000001B3);
    }
    return digest;
}

static uint64_t digest_after_program_over_deferred_byte(const uint32_t *values, size_t value_count,
                                                        uint32_t mixed_byte_count_after)
{
    const uint8_t requested = 0x00U;
    uint64_t digest = 0U;
    struct fsim_device *device = create_device(&sixteen_byte_sectors, 1U);
    struct choice_driver *choices = create_replay(values, value_count);

    defer_byte(device, 3U, 0x00U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 3U, &requested, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    expect_byte(device, 3U, 0x00U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device, &digest));
    TEST_ASSERT_EQUAL_HEX64(digest_model(device, 32U, mixed_byte_count_after), digest);
    choice_driver_destroy(choices);
    fsim_device_destroy(device);
    return digest;
}

/* A program of 0x00 over a deferred byte leaves byte 3 at 0x00 with no mark and no deferred bit,
 * whether the byte took the mixed outcome (the draws 3 and 0) or the state 1, programmed. The two
 * devices differ only in the count of mixed bytes, 1 and 0, and their digests are the digests of
 * the model with that count. */
static void test_state_digest_covers_the_count_of_mixed_bytes(void)
{
    const uint32_t mixed_then_first[2] = {3U, 0U};
    const uint32_t programmed[1] = {1U};

    (void)digest_after_program_over_deferred_byte(mixed_then_first, 2U, 1U);
    (void)digest_after_program_over_deferred_byte(programmed, 1U, 0U);
}

/* A program capture stores the count of mixed bytes, and its restore gives it back. With the bound
 * of 2, bytes 3, 5 and 7 are deferred. Byte 3 takes the mixed outcome (count 1), then a program at
 * byte 9 is captured, then byte 5 takes it too (count 2). The restore returns the device to the
 * count 1 with bytes 5 and 7 deferred again. Byte 5 takes the mixed outcome again, which the bound
 * allows only when the count went back to 1 and not stayed at 2. Byte 7 is then refused it with one
 * value drawn, the state, which the bound refuses only when the count went back to 1 and not to 0:
 * with the count 0 the state 3 is accepted and the subset draw is the one that fails. */
static void test_program_capture_restores_the_count_of_mixed_bytes(void)
{
    const uint32_t mixed_first_subset[2] = {3U, 0U};
    const uint32_t mixed_state_only[1] = {3U};
    const uint8_t request = 0x00U;
    uint8_t read_value = 0U;
    size_t drawn = SIZE_MAX;
    struct fsim_stats stats = {0U, 0U};
    struct fsim_device *device = create_device(&sixteen_byte_sectors, 2U);

    defer_byte(device, 3U, 0x00U);
    defer_byte(device, 5U, 0x00U);
    defer_byte(device, 7U, 0x00U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 3U, &read_value, 1U, mixed_first_subset, 2U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFEU, read_value);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_arm_program_capture(device, stats.operation_count + 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 9U, &request, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 5U, &read_value, 1U, mixed_first_subset, 2U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFEU, read_value);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_restore_program_capture(device));
    expect_byte(device, 5U, 0xFFU, 0x00U, 0xFFU, FSIM_LAST_READ_NONE);
    expect_byte(device, 7U, 0xFFU, 0x00U, 0xFFU, FSIM_LAST_READ_NONE);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          read_bytes(device, 5U, &read_value, 1U, mixed_first_subset, 2U, &drawn));
    TEST_ASSERT_EQUAL_HEX8(0xFEU, read_value);
    TEST_ASSERT_EQUAL_UINT(2U, drawn);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR,
                          read_bytes(device, 7U, &read_value, 1U, mixed_state_only, 1U, &drawn));
    TEST_ASSERT_EQUAL_UINT(0U, drawn);
    expect_byte(device, 7U, 0xFFU, 0x00U, 0xFFU, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* The setter refuses a NULL device. */
static void test_setting_the_bound_refuses_a_null_device(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_set_max_mixed_bytes(NULL, 1U));
}

/* The setter refuses a device that has run an operation and keeps its bound: byte 3 is deferred
 * after the refusal, and the mixed state is still refused at the first draw, with no value drawn.
 */
static void test_setting_the_bound_after_an_operation_is_refused_and_keeps_the_bound(void)
{
    const uint8_t value = 0x00U;
    const uint32_t mixed_then_first[2] = {3U, 0U};
    uint8_t read_value = 0U;
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(&sixteen_byte_sectors, 0U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, &value, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_set_max_mixed_bytes(device, 1U));
    defer_byte(device, 3U, 0x00U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR,
                          read_bytes(device, 3U, &read_value, 1U, mixed_then_first, 2U, &drawn));
    TEST_ASSERT_EQUAL_UINT(0U, drawn);
    fsim_device_destroy(device);
}

/* A device that does not resolve at first access refuses a bound above 0 and accepts the bound 0.
 */
static void test_setting_a_bound_above_zero_is_refused_on_a_device_that_does_not_resolve(void)
{
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_create(&sixteen_byte_sectors,
                                                             &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_set_max_mixed_bytes(device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_max_mixed_bytes(device, 0U));
    fsim_device_destroy(device);
}

/* A resolving device accepts the bounds 0, 1 and the largest value, and keeps the last one: after
 * 1, the largest value and 0, the mixed state of a deferred byte is refused at the first draw. */
static void
test_setting_the_bound_accepts_zero_one_and_the_largest_value_on_a_resolving_device(void)
{
    const uint32_t mixed_then_first[2] = {3U, 0U};
    uint8_t read_value = 0xA5U;
    size_t drawn = SIZE_MAX;
    struct fsim_device *device = create_device(&sixteen_byte_sectors, 0U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_max_mixed_bytes(device, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_max_mixed_bytes(device, UINT32_MAX));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_max_mixed_bytes(device, 0U));
    defer_byte(device, 3U, 0x00U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR,
                          read_bytes(device, 3U, &read_value, 1U, mixed_then_first, 2U, &drawn));
    TEST_ASSERT_EQUAL_UINT(0U, drawn);
    fsim_device_destroy(device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_mixed_byte_of_eight_deferred_bits_programs_the_lowest_bit_for_the_first_subset);
    RUN_TEST(test_mixed_byte_of_eight_deferred_bits_keeps_only_the_lowest_bit_for_the_last_subset);
    RUN_TEST(test_mixed_byte_of_eight_deferred_bits_refuses_the_draw_one_past_the_last_subset);
    RUN_TEST(test_mixed_byte_of_two_deferred_bits_programs_the_lowest_bit_for_the_first_subset);
    RUN_TEST(test_mixed_byte_of_two_deferred_bits_programs_the_higher_bit_for_the_last_subset);
    RUN_TEST(test_mixed_byte_of_two_deferred_bits_refuses_the_draw_one_past_the_last_subset);
    RUN_TEST(test_byte_with_one_deferred_bit_has_no_mixed_outcome);
    RUN_TEST(test_byte_with_one_deferred_bit_still_draws_the_three_states);
    RUN_TEST(test_bound_zero_refuses_the_mixed_state);
    RUN_TEST(test_bound_zero_keeps_the_three_states);
    RUN_TEST(test_mixed_byte_of_a_sparse_mask_programs_its_lowest_deferred_bit_first);
    RUN_TEST(test_mixed_byte_of_a_sparse_mask_programs_its_second_deferred_bit_for_the_draw_one);
    RUN_TEST(test_mixed_byte_of_a_sparse_mask_expands_the_number_over_the_deferred_bits);
    RUN_TEST(
        test_mixed_byte_of_a_sparse_mask_keeps_only_its_lowest_deferred_bit_for_the_last_subset);
    RUN_TEST(test_mixed_byte_of_a_sparse_mask_refuses_the_draw_one_past_the_last_subset);
    RUN_TEST(test_second_deferred_byte_draws_without_a_mixed_outcome_once_the_bound_is_used);
    RUN_TEST(test_refused_read_gives_back_the_mixed_byte_it_took);
    RUN_TEST(test_a_byte_that_stays_unchanged_leaves_the_bound_to_the_next_byte);
    RUN_TEST(test_a_bound_of_two_lets_two_bytes_take_the_mixed_outcome);
    RUN_TEST(test_read_of_a_mixed_byte_draws_nothing);
    RUN_TEST(test_program_over_a_deferred_byte_takes_the_mixed_outcome_first);
    RUN_TEST(test_torn_erase_resolves_a_deferred_byte_with_the_mixed_outcome_first);
    RUN_TEST(test_state_digest_covers_the_count_of_mixed_bytes);
    RUN_TEST(test_program_capture_restores_the_count_of_mixed_bytes);
    RUN_TEST(test_setting_the_bound_refuses_a_null_device);
    RUN_TEST(test_setting_the_bound_after_an_operation_is_refused_and_keeps_the_bound);
    RUN_TEST(test_setting_a_bound_above_zero_is_refused_on_a_device_that_does_not_resolve);
    RUN_TEST(test_setting_the_bound_accepts_zero_one_and_the_largest_value_on_a_resolving_device);
    return UNITY_END();
}
