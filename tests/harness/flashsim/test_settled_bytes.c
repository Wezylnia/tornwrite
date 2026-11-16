#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>

#include "unity.h"

/* The settling of read unstable bytes. The device has 2 sectors of 16 bytes, read and programmed
 * one byte at a time, and resolves at first access with a bound of one value change. A torn
 * one-byte program of 0xA5 over the erased 0xFF leaves the bits 0xFF & ~0xA5 = 0x5A, which the
 * program would clear, deferred. The first access of the byte draws their state: 0 unchanged, 1
 * programmed, 2 unstable. A read of a byte with unstable bits then draws one value for them: 0
 * reads the stored bits with the unstable bits cleared (0xFF & ~0x5A = 0xA5) and 1 reads them set
 * (0xFF). The settling stores the opposite of the last value that a read drew. The only status of
 * fsim_device_settle_read_unstable_bytes is INVALID_ARGUMENT. */

static const struct fsim_geometry byte_geometry = {16U, 2U, 1U, 1U};
static const uint8_t torn_value = 0xA5U;

void setUp(void)
{
}

void tearDown(void)
{
}

static struct fsim_device *create_resolving_device(void)
{
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&byte_geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_resolve_at_first_access(device, 1U));
    return device;
}

static struct choice_driver *create_replay(const uint32_t *values, size_t value_count)
{
    struct choice_driver *driver = NULL;

    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(values, value_count, &driver));
    return driver;
}

/* Interrupts a one-byte program of `requested` at `address` before its unit completes. The cut is
 * armed at the next operation, and the device stays interrupted. */
static void tear_program_of(struct fsim_device *device, size_t address, uint8_t requested)
{
    const uint32_t completed_units[1] = {0U};
    struct choice_driver *torn_choices = create_replay(completed_units, 1U);
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              device, stats.operation_count + 1U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, address, &requested, 1U));
    choice_driver_destroy(torn_choices);
}

/* Interrupts a one-byte program of 0xA5 at `address` and reopens the device, so its eligible bits
 * are deferred. */
static void defer_byte_at(struct fsim_device *device, size_t address)
{
    tear_program_of(device, address, torn_value);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
}

/* Reads the byte at `address` with the given choices and checks the value read. */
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

/* Checks every field of the state of the byte at `address`. The output starts filled with 0xA5,
 * so a field that the query leaves unwritten fails. */
static void expect_byte_state(const struct fsim_device *device, size_t address, uint8_t stored,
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

/* Settles the device and returns the number of settled bytes. The count starts at SIZE_MAX, so a
 * call that does not write it fails. */
static size_t settle_bytes(struct fsim_device *device)
{
    size_t settled_count = SIZE_MAX;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_settle_read_unstable_bytes(device, &settled_count));
    return settled_count;
}

static void count_operation(void *context, uint64_t operation_index,
                            enum fsim_trace_operation operation, uint64_t address_bytes,
                            uint64_t length_bytes)
{
    size_t *count = context;

    (void)operation_index;
    (void)operation;
    (void)address_bytes;
    (void)length_bytes;
    ++*count;
}

/* Byte 3 draws the state 2, unstable, and the value 0: the read returns 0xA5 and the byte holds
 * 0xFF, the unstable mask 0x5A and the last value 0. The settling stores the opposite of 0, so the
 * unstable bits are set: the byte holds 0xFF with no marks, and a read with no values to draw
 * returns 0xFF. */
static void
test_settle_after_a_read_of_zero_sets_the_unstable_bits_and_later_reads_draw_nothing(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    struct fsim_device *device = create_resolving_device();

    defer_byte_at(device, 3U);
    read_byte(device, 3U, unstable_then_zero, 2U, 0xA5U);
    expect_byte_state(device, 3U, 0xFFU, 0x5AU, 0x00U, FSIM_LAST_READ_ZERO);
    TEST_ASSERT_EQUAL_UINT(1U, settle_bytes(device));
    expect_byte_state(device, 3U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    read_byte(device, 3U, NULL, 0U, 0xFFU);
    fsim_device_destroy(device);
}

/* Byte 3 draws the state 2 and the value 1: the read returns 0xFF and the last value is 1. The
 * settling clears the unstable bits: the byte holds 0xFF & ~0x5A = 0xA5 with no marks, and a read
 * with no values to draw returns 0xA5. */
static void
test_settle_after_a_read_of_one_clears_the_unstable_bits_and_later_reads_draw_nothing(void)
{
    const uint32_t unstable_then_one[2] = {2U, 1U};
    struct fsim_device *device = create_resolving_device();

    defer_byte_at(device, 3U);
    read_byte(device, 3U, unstable_then_one, 2U, 0xFFU);
    expect_byte_state(device, 3U, 0xFFU, 0x5AU, 0x00U, FSIM_LAST_READ_ONE);
    TEST_ASSERT_EQUAL_UINT(1U, settle_bytes(device));
    expect_byte_state(device, 3U, 0xA5U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    read_byte(device, 3U, NULL, 0U, 0xA5U);
    fsim_device_destroy(device);
}

/* Bytes 0 and 1 are deferred, and only byte 0 is read, with the state 2 and the value 1. Byte 0
 * settles to 0xA5; byte 1 has no last value and keeps its deferred bits 0x5A. */
static void test_settle_keeps_a_deferred_byte_that_no_read_covered(void)
{
    const uint32_t unstable_then_one[2] = {2U, 1U};
    struct fsim_device *device = create_resolving_device();

    defer_byte_at(device, 0U);
    defer_byte_at(device, 1U);
    read_byte(device, 0U, unstable_then_one, 2U, 0xFFU);
    TEST_ASSERT_EQUAL_UINT(1U, settle_bytes(device));
    expect_byte_state(device, 0U, 0xA5U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    expect_byte_state(device, 1U, 0xFFU, 0x00U, 0x5AU, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* A device that does not resolve at first access keeps no last read value. The torn program of 0xA5
 * draws 0 completed units, then the state 2 for each of the four eligible bits 1, 3, 4 and 6, so
 * the byte holds 0xFF with the unstable mask 0x5A and no last value. The settling counts none and
 * changes nothing. */
static void test_settle_keeps_an_unstable_byte_on_a_device_that_does_not_resolve(void)
{
    const uint32_t completed_then_unstable[5] = {0U, 2U, 2U, 2U, 2U};
    struct fsim_device *device = NULL;
    struct choice_driver *torn_choices = create_replay(completed_then_unstable, 5U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&byte_geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(device, 1U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 3U, &torn_value, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    expect_byte_state(device, 3U, 0xFFU, 0x5AU, 0x00U, FSIM_LAST_READ_NONE);
    TEST_ASSERT_EQUAL_UINT(0U, settle_bytes(device));
    expect_byte_state(device, 3U, 0xFFU, 0x5AU, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
    choice_driver_destroy(torn_choices);
}

/* With a bound of one value change, byte 0 reads 0 and then 1, which is the one change, and
 * settles to 0xA5. Byte 2 then draws the state 2 and the value 0 on its first read. A second read
 * of byte 2 draws nothing, because the device has reached its bound and the byte has a last value,
 * and returns 0xA5. A settling that reset the count would make that read draw. */
static void test_settle_leaves_the_value_change_count_so_a_later_byte_keeps_its_value(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    const uint32_t one[1] = {1U};
    struct fsim_device *device = create_resolving_device();

    defer_byte_at(device, 0U);
    read_byte(device, 0U, unstable_then_zero, 2U, 0xA5U);
    read_byte(device, 0U, one, 1U, 0xFFU);
    TEST_ASSERT_EQUAL_UINT(1U, settle_bytes(device));
    expect_byte_state(device, 0U, 0xA5U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    defer_byte_at(device, 2U);
    read_byte(device, 2U, unstable_then_zero, 2U, 0xA5U);
    read_byte(device, 2U, NULL, 0U, 0xA5U);
    expect_byte_state(device, 2U, 0xFFU, 0x5AU, 0x00U, FSIM_LAST_READ_ZERO);
    fsim_device_destroy(device);
}

/* The settling of a read byte, with a driver and an observer attached and a torn program armed at
 * the next operation, leaves the counters as they were, draws no choice and reports no operation.
 * The armed program still falls on the next operation, so the settling was not counted. */
static void test_settle_is_not_an_operation_and_draws_no_choice(void)
{
    const uint32_t unstable_then_one[2] = {2U, 1U};
    const uint32_t unused[2] = {2U, 1U};
    const uint32_t completed_units[1] = {0U};
    struct fsim_device *device = create_resolving_device();
    struct choice_driver *choices = create_replay(unused, 2U);
    struct choice_driver *torn_choices = create_replay(completed_units, 1U);
    struct fsim_stats before = {0U, 0U};
    struct fsim_stats after = {0U, 0U};
    const uint32_t *recorded = NULL;
    size_t recorded_count = SIZE_MAX;
    size_t observed_operations = 0U;

    defer_byte_at(device, 3U);
    read_byte(device, 3U, unstable_then_one, 2U, 0xFFU);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              device, count_operation, &observed_operations));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &before));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              device, before.operation_count + 1U, torn_choices));
    TEST_ASSERT_EQUAL_UINT(1U, settle_bytes(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &after));
    TEST_ASSERT_EQUAL_UINT64(before.operation_count, after.operation_count);
    TEST_ASSERT_EQUAL_UINT64(before.simulated_time_ns, after.simulated_time_ns);
    TEST_ASSERT_EQUAL_UINT(0U, observed_operations);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(choices, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(0U, recorded_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 5U, &torn_value, 1U));
    TEST_ASSERT_EQUAL_UINT(1U, observed_operations);
    fsim_device_destroy(device);
    choice_driver_destroy(choices);
    choice_driver_destroy(torn_choices);
}

/* Byte 0 reads the state 2 and the value 1, so it holds 0xFF with the unstable mask 0x5A and the
 * last value 1. A second torn program of 0x0F over it defers the bits 0xFF & ~0x0F = 0xF0. The
 * settling clears the unstable bits, so the byte holds 0xFF & ~0x5A = 0xA5, and leaves the
 * deferred bits 0xF0. */
static void test_settle_keeps_the_deferred_bits_of_a_settled_byte(void)
{
    const uint32_t unstable_then_one[2] = {2U, 1U};
    struct fsim_device *device = create_resolving_device();

    defer_byte_at(device, 0U);
    read_byte(device, 0U, unstable_then_one, 2U, 0xFFU);
    tear_program_of(device, 0U, 0x0FU);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    expect_byte_state(device, 0U, 0xFFU, 0x5AU, 0xF0U, FSIM_LAST_READ_ONE);
    TEST_ASSERT_EQUAL_UINT(1U, settle_bytes(device));
    expect_byte_state(device, 0U, 0xA5U, 0x00U, 0xF0U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* Byte 0 is the first and byte 31 the last of the 32 bytes of the device. Byte 0 reads the value 0
 * and byte 31 the value 1, so the settling sets the unstable bits of byte 0 (0xFF) and clears those
 * of byte 31 (0xA5), and counts both. */
static void test_settle_settles_the_first_and_the_last_byte_of_the_device(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    const uint32_t unstable_then_one[2] = {2U, 1U};
    struct fsim_device *device = create_resolving_device();

    defer_byte_at(device, 0U);
    defer_byte_at(device, 31U);
    read_byte(device, 0U, unstable_then_zero, 2U, 0xA5U);
    read_byte(device, 31U, unstable_then_one, 2U, 0xFFU);
    TEST_ASSERT_EQUAL_UINT(2U, settle_bytes(device));
    expect_byte_state(device, 0U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    expect_byte_state(device, 31U, 0xA5U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* A fresh device has no unstable byte: the settling counts none and leaves the state digest as it
 * was. */
static void test_settle_of_a_device_without_unstable_bytes_settles_none(void)
{
    struct fsim_device *device = create_resolving_device();
    uint64_t digest_before = 0U;
    uint64_t digest_after = 0U;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device, &digest_before));
    TEST_ASSERT_EQUAL_UINT(0U, settle_bytes(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device, &digest_after));
    TEST_ASSERT_EQUAL_HEX64(digest_before, digest_after);
    fsim_device_destroy(device);
}

/* Byte 0 is read with the value 1. A torn program at byte 1 then interrupts the device, and the
 * settling of byte 0 works on the interrupted device, which stays interrupted. */
static void test_settle_works_on_an_interrupted_device_and_leaves_it_interrupted(void)
{
    const uint32_t unstable_then_one[2] = {2U, 1U};
    struct fsim_device *device = create_resolving_device();
    bool interrupted = false;

    defer_byte_at(device, 0U);
    read_byte(device, 0U, unstable_then_one, 2U, 0xFFU);
    tear_program_of(device, 1U, torn_value);
    TEST_ASSERT_EQUAL_UINT(1U, settle_bytes(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(device, &interrupted));
    TEST_ASSERT_TRUE(interrupted);
    expect_byte_state(device, 0U, 0xA5U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* A NULL device is refused and leaves the count; a NULL count is refused and leaves the device,
 * whose read unstable byte keeps its mask and its last value. */
static void test_settle_refuses_null_arguments_and_leaves_the_count_and_the_device(void)
{
    const uint32_t unstable_then_one[2] = {2U, 1U};
    struct fsim_device *device = create_resolving_device();
    size_t settled_count = 77U;
    uint64_t digest_before = 0U;
    uint64_t digest_after = 0U;

    defer_byte_at(device, 0U);
    read_byte(device, 0U, unstable_then_one, 2U, 0xFFU);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device, &digest_before));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_settle_read_unstable_bytes(NULL, &settled_count));
    TEST_ASSERT_EQUAL_UINT(77U, settled_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_settle_read_unstable_bytes(device, NULL));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device, &digest_after));
    TEST_ASSERT_EQUAL_HEX64(digest_before, digest_after);
    expect_byte_state(device, 0U, 0xFFU, 0x5AU, 0x00U, FSIM_LAST_READ_ONE);
    fsim_device_destroy(device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_settle_after_a_read_of_zero_sets_the_unstable_bits_and_later_reads_draw_nothing);
    RUN_TEST(test_settle_after_a_read_of_one_clears_the_unstable_bits_and_later_reads_draw_nothing);
    RUN_TEST(test_settle_keeps_a_deferred_byte_that_no_read_covered);
    RUN_TEST(test_settle_keeps_an_unstable_byte_on_a_device_that_does_not_resolve);
    RUN_TEST(test_settle_leaves_the_value_change_count_so_a_later_byte_keeps_its_value);
    RUN_TEST(test_settle_is_not_an_operation_and_draws_no_choice);
    RUN_TEST(test_settle_keeps_the_deferred_bits_of_a_settled_byte);
    RUN_TEST(test_settle_settles_the_first_and_the_last_byte_of_the_device);
    RUN_TEST(test_settle_of_a_device_without_unstable_bytes_settles_none);
    RUN_TEST(test_settle_works_on_an_interrupted_device_and_leaves_it_interrupted);
    RUN_TEST(test_settle_refuses_null_arguments_and_leaves_the_count_and_the_device);
    return UNITY_END();
}
