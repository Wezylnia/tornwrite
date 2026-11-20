#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>

#include "unity.h"

/* Reads of byte ranges with and without deferred or unstable bytes, in both read modes.
 *
 * A range whose bytes hold no deferred bit and no unstable bit reads as its stored bytes: the read
 * draws no choice, leaves the whole device state as it was and allocates no memory. A range that
 * holds one such byte, at its first byte, its last byte or between them, resolves or draws for it.
 * A byte just before or just after the range does not matter. The enumerated cases cover the range
 * lengths around the width of the word that the scan of the masks reads, at two start addresses.
 *
 * Statuses that no test returns: NO_MEMORY, from the host allocations of a read, which a test
 * cannot make fail. */

#define DEVICE_BYTES  64U
#define MARK_VALUE    0x00U
#define CHANGES_BOUND 100U

static const struct fsim_geometry device_geometry = {DEVICE_BYTES, 1U, 1U, 1U};
static const size_t range_lengths[] = {1U, 7U, 8U, 9U, 15U, 16U, 17U};
static const size_t start_addresses[] = {0U, 3U};
static const uint32_t no_unit_completed[1] = {0U};

static size_t allocation_count;

/* The allocation call of the process; the test counts the calls between two points. */
/* NOLINTNEXTLINE(*-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,*-identifier-naming) */
extern void *__real_malloc(size_t size);

/* NOLINTNEXTLINE(*-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,*-identifier-naming) */
void *__wrap_malloc(size_t size)
{
    ++allocation_count;
    return __real_malloc(size);
}

void setUp(void)
{
    allocation_count = 0U;
}

void tearDown(void)
{
}

static uint8_t pattern_byte(size_t address)
{
    return (uint8_t)(0x10U + address);
}

static struct choice_driver *create_replay(const uint32_t *values, size_t value_count)
{
    struct choice_driver *driver = NULL;
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_replay(values, value_count, &driver));
    return driver;
}

static uint64_t state_digest(const struct fsim_device *device)
{
    uint64_t digest = 0U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device, &digest));
    return digest;
}

/* Creates a device that resolves at first access, with the pattern programmed over its bytes. */
static struct fsim_device *create_pattern_device(void)
{
    uint8_t pattern[DEVICE_BYTES] = {0U};
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&device_geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_resolve_at_first_access(device, CHANGES_BOUND));
    for (size_t index = 0U; index < DEVICE_BYTES; ++index) {
        pattern[index] = pattern_byte(index);
    }
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, pattern, DEVICE_BYTES));
    return device;
}

/* Interrupts a one-byte program of MARK_VALUE at `address` before its unit completes, so that every
 * bit of the pattern byte is deferred, and reopens the device. */
static void defer_byte(struct fsim_device *device, size_t address)
{
    const uint8_t request_bytes[1] = {MARK_VALUE};
    struct choice_driver *torn_choices = create_replay(no_unit_completed, 1U);
    struct fsim_stats stats = {0U, 0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device, &stats));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(
                                              device, stats.operation_count + 1U, torn_choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, address, request_bytes, 1U));
    choice_driver_destroy(torn_choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
}

/* Makes the byte at `address` unstable: it is deferred, and its first read draws the state 2,
 * unstable, and then the value 1, so that the byte keeps its stored value. */
static void make_byte_unstable(struct fsim_device *device, size_t address)
{
    const uint32_t first_read[2] = {2U, 1U};
    uint8_t byte = 0U;
    struct choice_driver *choices = create_replay(first_read, 2U);

    defer_byte(device, address);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, address, &byte, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    TEST_ASSERT_EQUAL_UINT8(pattern_byte(address), byte);
    choice_driver_destroy(choices);
}

/* Reads the range with no choice driver attached, which fails on any draw, and asserts that the
 * range holds the pattern, that the state digest is unchanged and that the read allocated nothing.
 */
static void assert_clean_read(struct fsim_device *device, size_t address, size_t length)
{
    uint8_t actual[DEVICE_BYTES] = {0U};
    uint8_t expected[DEVICE_BYTES] = {0U};
    const uint64_t digest_before = state_digest(device);

    for (size_t index = 0U; index < length; ++index) {
        expected[index] = pattern_byte(address + index);
    }
    allocation_count = 0U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, address, actual, length));
    TEST_ASSERT_EQUAL_UINT(0U, allocation_count);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, actual, length);
    TEST_ASSERT_EQUAL_UINT64(digest_before, state_digest(device));
}

/* Reads the range with a driver that supplies `value`, and returns the status. The driver holds one
 * value, so a read that draws twice fails with CHOICE_ERROR. */
static enum fsim_status read_with_one_draw(struct fsim_device *device, size_t address,
                                           uint8_t *buffer, size_t length, uint32_t value)
{
    const uint32_t values[1] = {value};
    struct choice_driver *choices = create_replay(values, 1U);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, choices));
    const enum fsim_status status = fsim_read(device, address, buffer, length);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_set_choice_driver(device, NULL));
    choice_driver_destroy(choices);
    return status;
}

/* A device whose bytes hold no mark: the range reads as the pattern with nothing drawn. */
static void test_resolving_read_of_an_unmarked_device_draws_nothing(void)
{
    struct fsim_device *device = create_pattern_device();

    assert_clean_read(device, 0U, DEVICE_BYTES);
    assert_clean_read(device, 5U, 1U);
    fsim_device_destroy(device);
}

/* The same, with the marked byte outside the range: just before the range, just after it, and far
 * from it. The mark stays and a later read of that byte still draws. */
static void test_resolving_read_beside_a_deferred_byte_leaves_it_deferred(void)
{
    uint8_t actual[1] = {0U};
    struct fsim_device *device = create_pattern_device();

    defer_byte(device, 8U);
    assert_clean_read(device, 0U, 8U);
    assert_clean_read(device, 9U, 7U);
    assert_clean_read(device, 16U, 48U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_read(device, 8U, actual, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_one_draw(device, 8U, actual, 1U, 0U));
    TEST_ASSERT_EQUAL_UINT8(pattern_byte(8U), actual[0]);
    assert_clean_read(device, 0U, DEVICE_BYTES);
    fsim_device_destroy(device);
}

static void test_resolving_read_beside_an_unstable_byte_leaves_it_unstable(void)
{
    uint8_t actual[1] = {0xEEU};
    struct fsim_device *device = create_pattern_device();

    make_byte_unstable(device, 8U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_one_draw(device, 8U, actual, 1U, 0U));
    TEST_ASSERT_EQUAL_UINT8(MARK_VALUE, actual[0]);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_with_one_draw(device, 8U, actual, 1U, 1U));
    TEST_ASSERT_EQUAL_UINT8(pattern_byte(8U), actual[0]);
    assert_clean_read(device, 0U, 8U);
    assert_clean_read(device, 9U, 55U);
    fsim_device_destroy(device);
}

/* One enumerated case: a mark at `address + offset`, where the offset is below zero for the byte
 * before the range and `length` for the byte after it. A mark inside the range makes the read draw
 * once; a mark outside leaves the read clean. `unstable` selects the kind of mark. */
static void run_marked_case(size_t address, size_t length, long offset, bool unstable)
{
    uint8_t actual[DEVICE_BYTES] = {0U};
    uint8_t expected[DEVICE_BYTES] = {0U};
    const size_t mark = (size_t)((long)address + offset);
    const bool inside = offset >= 0 && (size_t)offset < length;
    struct fsim_device *device = create_pattern_device();

    if (unstable) {
        make_byte_unstable(device, mark);
    } else {
        defer_byte(device, mark);
    }
    if (!inside) {
        assert_clean_read(device, address, length);
        fsim_device_destroy(device);
        return;
    }
    for (size_t index = 0U; index < length; ++index) {
        expected[index] = pattern_byte(address + index);
    }
    expected[(size_t)offset] = unstable ? MARK_VALUE : pattern_byte(mark);
    TEST_ASSERT_EQUAL_INT_MESSAGE(FSIM_STATUS_CHOICE_ERROR,
                                  fsim_read(device, address, actual, length),
                                  "the range with a mark draws nothing");
    TEST_ASSERT_EQUAL_INT_MESSAGE(FSIM_STATUS_OK,
                                  read_with_one_draw(device, address, actual, length, 0U),
                                  "the range with a mark does not draw exactly once");
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, actual, length);
    fsim_device_destroy(device);
}

static void run_marked_cases(bool unstable)
{
    for (size_t length_index = 0U; length_index < sizeof(range_lengths) / sizeof(range_lengths[0]);
         ++length_index) {
        for (size_t start_index = 0U;
             start_index < sizeof(start_addresses) / sizeof(start_addresses[0]); ++start_index) {
            const size_t length = range_lengths[length_index];
            const size_t address = start_addresses[start_index];
            for (long offset = address == 0U ? 0 : -1; offset <= (long)length; ++offset) {
                run_marked_case(address, length, offset, unstable);
            }
        }
    }
}

static void test_resolving_read_draws_for_a_deferred_byte_only_inside_its_range(void)
{
    run_marked_cases(false);
}

static void test_resolving_read_draws_for_an_unstable_byte_only_inside_its_range(void)
{
    run_marked_cases(true);
}

/* A plain device. The torn program of the eight-byte request leaves bit 2 of byte 2 and bit 4 of
 * byte 3 unstable (the states are those of the torn-program tests of test_torn_ops.c). */
static struct fsim_device *create_plain_device_with_two_unstable_bytes(void)
{
    static const struct fsim_geometry geometry = {8U, 1U, 1U, 2U};
    static const uint32_t states[9] = {1U, 1U, 0U, 2U, 1U, 0U, 1U, 2U, 1U};
    static const uint8_t request[8] = {0x00U, 0xFFU, 0xF0U, 0xCCU, 0x00U, 0x00U, 0x00U, 0x00U};
    struct choice_driver *choices = create_replay(states, 9U);
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_torn_program(device, 1U, choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_POWER_CUT, fsim_program(device, 0U, request, 8U));
    choice_driver_destroy(choices);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(device));
    return device;
}

/* The ranges before and after the unstable bytes 2 and 3 read as stored bytes with nothing drawn
 * and with no allocation; a range that holds either byte, or both, draws for them. */
static void test_plain_read_draws_only_for_a_range_that_holds_an_unstable_byte(void)
{
    const uint8_t stored_before[2] = {0x00U, 0xFFU};
    const uint8_t stored_after[4] = {0xFFU, 0xFFU, 0xFFU, 0xFFU};
    uint8_t actual[8] = {0U};
    struct fsim_device *device = create_plain_device_with_two_unstable_bytes();
    const uint64_t digest = state_digest(device);

    allocation_count = 0U;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, actual, 2U));
    TEST_ASSERT_EQUAL_UINT(0U, allocation_count);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(stored_before, actual, 2U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 4U, actual, 4U));
    TEST_ASSERT_EQUAL_UINT(0U, allocation_count);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(stored_after, actual, 4U);
    TEST_ASSERT_EQUAL_UINT64(digest, state_digest(device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_read(device, 2U, actual, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_read(device, 3U, actual, 1U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_read(device, 1U, actual, 3U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_CHOICE_ERROR, fsim_read(device, 0U, actual, 8U));
    fsim_device_destroy(device);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_resolving_read_of_an_unmarked_device_draws_nothing);
    RUN_TEST(test_resolving_read_beside_a_deferred_byte_leaves_it_deferred);
    RUN_TEST(test_resolving_read_beside_an_unstable_byte_leaves_it_unstable);
    RUN_TEST(test_resolving_read_draws_for_a_deferred_byte_only_inside_its_range);
    RUN_TEST(test_resolving_read_draws_for_an_unstable_byte_only_inside_its_range);
    RUN_TEST(test_plain_read_draws_only_for_a_range_that_holds_an_unstable_byte);
    return UNITY_END();
}
