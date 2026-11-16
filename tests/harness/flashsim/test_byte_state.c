#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>

#include "unity.h"

/* The byte-state query. The device has 2 sectors of 16 bytes, read and programmed one byte at a
 * time, and resolves at first access with a bound of one value change. A torn one-byte program of
 * 0xA5 over the erased 0xFF leaves the bits 0xFF & ~0xA5 = 0x5A, which the program would clear,
 * deferred. The first access of the byte draws their state: 0 unchanged, 1 programmed, 2 unstable.
 * A read of a byte with unstable bits then draws one value for them: 0 or 1. */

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

/* Interrupts a one-byte program of 0xA5 at `address` before its unit completes. The cut is armed
 * at the next operation, and the device stays interrupted. */
static void tear_program_at(struct fsim_device *device, size_t address)
{
    const uint32_t completed_units[1] = {0U};
    struct choice_driver *torn_choices = create_replay(completed_units, 1U);
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              device, stats.operation_count + 1U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, address, &torn_value, 1U));
    choice_driver_destroy(torn_choices);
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

static void test_byte_state_of_a_fresh_device_is_erased_with_no_marks(void)
{
    struct fsim_device *device = create_resolving_device();

    expect_byte_state(device, 0U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* The torn program at byte 0 defers 0x5A there while the device is interrupted, and byte 1 keeps
 * no mark. After a reopen, a torn program at byte 31, the last of the device, defers 0x5A there. */
static void test_byte_state_reports_deferred_bits_at_the_first_and_the_last_byte(void)
{
    struct fsim_device *device = create_resolving_device();

    tear_program_at(device, 0U);
    expect_byte_state(device, 0U, 0xFFU, 0x00U, 0x5AU, FSIM_LAST_READ_NONE);
    expect_byte_state(device, 1U, 0xFFU, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    tear_program_at(device, 31U);
    expect_byte_state(device, 31U, 0xFFU, 0x00U, 0x5AU, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* The first read of byte 3 draws the state 1 for its deferred bits: they are programmed, and the
 * byte stores 0xA5 with no marks. */
static void test_byte_state_reports_programmed_bits_after_their_first_read(void)
{
    const uint32_t programmed[1] = {1U};
    struct fsim_device *device = create_resolving_device();

    tear_program_at(device, 3U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    read_byte(device, 3U, programmed, 1U, 0xA5U);
    expect_byte_state(device, 3U, 0xA5U, 0x00U, 0x00U, FSIM_LAST_READ_NONE);
    fsim_device_destroy(device);
}

/* The first read of byte 3 draws the state 2, unstable, and the value 0: the read returns
 * 0xFF & ~0x5A = 0xA5, the stored value stays 0xFF and the unstable mask is 0x5A. A second read
 * draws 1 and returns 0xFF, the one value change that the bound allows. */
static void test_byte_state_reports_unstable_bits_and_the_value_their_read_drew(void)
{
    const uint32_t unstable_then_zero[2] = {2U, 0U};
    const uint32_t one[1] = {1U};
    struct fsim_device *device = create_resolving_device();

    tear_program_at(device, 3U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    read_byte(device, 3U, unstable_then_zero, 2U, 0xA5U);
    expect_byte_state(device, 3U, 0xFFU, 0x5AU, 0x00U, FSIM_LAST_READ_ZERO);
    read_byte(device, 3U, one, 1U, 0xFFU);
    expect_byte_state(device, 3U, 0xFFU, 0x5AU, 0x00U, FSIM_LAST_READ_ONE);
    fsim_device_destroy(device);
}

/* A query of the deferred byte 3, with a driver and an observer attached, leaves the byte deferred,
 * the state digest and the counters as they were, draws no choice and reports no operation. */
static void test_byte_state_changes_no_state_and_draws_no_choice(void)
{
    const uint32_t values[2] = {2U, 1U};
    struct fsim_device *device = create_resolving_device();
    struct choice_driver *choices = create_replay(values, 2U);
    struct fsim_stats before = {0U, 0U};
    struct fsim_stats after = {0U, 0U};
    uint64_t digest_before = 0U;
    uint64_t digest_after = 0U;
    const uint32_t *recorded = NULL;
    size_t recorded_count = SIZE_MAX;
    size_t observed_operations = 0U;

    tear_program_at(device, 3U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_operation_observer(
                                              device, count_operation, &observed_operations));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &before));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device, &digest_before));
    expect_byte_state(device, 3U, 0xFFU, 0x00U, 0x5AU, FSIM_LAST_READ_NONE);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &after));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device, &digest_after));
    TEST_ASSERT_EQUAL_HEX64(digest_before, digest_after);
    TEST_ASSERT_EQUAL_UINT64(before.operation_count, after.operation_count);
    TEST_ASSERT_EQUAL_UINT64(before.simulated_time_ns, after.simulated_time_ns);
    TEST_ASSERT_EQUAL_UINT(0U, observed_operations);
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_get_recorded(choices, &recorded, &recorded_count));
    TEST_ASSERT_EQUAL_UINT(0U, recorded_count);
    fsim_device_destroy(device);
    choice_driver_destroy(choices);
}

/* Byte 32 is the first past the 32 bytes of the device, and SIZE_MAX the largest address. */
static void test_byte_state_refuses_an_address_past_the_device_and_leaves_the_output(void)
{
    struct fsim_device *device = create_resolving_device();
    struct fsim_byte_state state;
    struct fsim_byte_state untouched;

    memset(&state, 0xA5, sizeof(state));
    memset(&untouched, 0xA5, sizeof(untouched));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE,
                          fsim_device_get_byte_state(device, 32U, &state));
    TEST_ASSERT_EQUAL_MEMORY(&untouched, &state, sizeof(state));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE,
                          fsim_device_get_byte_state(device, SIZE_MAX, &state));
    TEST_ASSERT_EQUAL_MEMORY(&untouched, &state, sizeof(state));
    fsim_device_destroy(device);
}

static void test_byte_state_refuses_null_arguments_and_leaves_the_output(void)
{
    struct fsim_device *device = create_resolving_device();
    struct fsim_byte_state state;
    struct fsim_byte_state untouched;

    memset(&state, 0xA5, sizeof(state));
    memset(&untouched, 0xA5, sizeof(untouched));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_get_byte_state(NULL, 0U, &state));
    TEST_ASSERT_EQUAL_MEMORY(&untouched, &state, sizeof(state));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          fsim_device_get_byte_state(device, 0U, NULL));
    fsim_device_destroy(device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_byte_state_of_a_fresh_device_is_erased_with_no_marks);
    RUN_TEST(test_byte_state_reports_deferred_bits_at_the_first_and_the_last_byte);
    RUN_TEST(test_byte_state_reports_programmed_bits_after_their_first_read);
    RUN_TEST(test_byte_state_reports_unstable_bits_and_the_value_their_read_drew);
    RUN_TEST(test_byte_state_changes_no_state_and_draws_no_choice);
    RUN_TEST(test_byte_state_refuses_an_address_past_the_device_and_leaves_the_output);
    RUN_TEST(test_byte_state_refuses_null_arguments_and_leaves_the_output);
    return UNITY_END();
}
