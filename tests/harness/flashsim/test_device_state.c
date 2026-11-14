/* Tests of the device state copy: a state taken from a device and restored later gives back the
 * flash, its per-byte and per-sector state, and its counters, so that the restored device continues
 * as a device that never ran the operations after the copy. Statuses that no test returns:
 * NO_MEMORY, from the host allocations of the copy, which a test cannot make fail. */

#include <stdbool.h>
#include <stdint.h>

#include <flashsim/flashsim.h>

#include "unity.h"

/* Two sectors of eight bytes, read and programmed in one-byte units. */
static const struct fsim_geometry state_geometry = {8U, 2U, 1U, 1U};

static struct fsim_device *device_a;
static struct fsim_device *device_b;
static struct fsim_device_state *state;

void setUp(void)
{
    device_a = NULL;
    device_b = NULL;
    state = NULL;
}

void tearDown(void)
{
    fsim_device_state_free(state);
    state = NULL;
    fsim_device_destroy(device_a);
    device_a = NULL;
    fsim_device_destroy(device_b);
    device_b = NULL;
}

static void create_devices(void)
{
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_create(&state_geometry, &fsim_profile_generic_nor, &device_a));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_create(&state_geometry, &fsim_profile_generic_nor, &device_b));
}

/* The operations before the copy: one program in sector 0, and one erase of sector 1. */
static void run_before_copy(struct fsim_device *device)
{
    const uint8_t first[] = {0xA5U, 0x5AU};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, first, sizeof(first)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 1U));
}

/* The operations after the copy: erase sector 0, program it again, and program sector 1. */
static void run_after_copy(struct fsim_device *device)
{
    const uint8_t second[] = {0x3CU};
    const uint8_t third[] = {0x77U, 0x88U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(device, 0U));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 0U, second, sizeof(second)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(device, 8U, third, sizeof(third)));
}

void test_restored_device_reads_the_bytes_and_counts_of_the_moment_copied(void)
{
    uint8_t bytes[2] = {0U, 0U};
    uint64_t erase_count = 99U;
    struct fsim_stats stats = {0U, 0U};

    create_devices();
    run_before_copy(device_a);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_state_take(device_a, &state));
    run_after_copy(device_a);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_state_restore(device_a, state));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device_a, &stats));
    TEST_ASSERT_EQUAL_UINT64((uint64_t)2U, stats.operation_count);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device_a, 0U, bytes, 2U));
    const uint8_t expected[] = {0xA5U, 0x5AU};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, bytes, 2U);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(device_a, 0U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64((uint64_t)0U, erase_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(device_a, 1U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64((uint64_t)1U, erase_count);
}

void test_restored_device_continues_as_a_device_that_never_ran_the_later_operations(void)
{
    uint64_t digest_a = 0U;
    uint64_t digest_b = 0U;
    struct fsim_stats stats_a = {0U, 0U};
    struct fsim_stats stats_b = {0U, 0U};

    create_devices();
    run_before_copy(device_a);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_state_take(device_a, &state));
    run_after_copy(device_a);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_state_restore(device_a, state));
    run_after_copy(device_a);

    run_before_copy(device_b);
    run_after_copy(device_b);

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device_a, &digest_a));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_state_digest(device_b, &digest_b));
    TEST_ASSERT_EQUAL_UINT64(digest_b, digest_a);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device_a, &stats_a));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(device_b, &stats_b));
    TEST_ASSERT_EQUAL_UINT64(stats_b.operation_count, stats_a.operation_count);
}

void test_copy_and_restore_refuse_null_arguments(void)
{
    create_devices();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_state_take(NULL, &state));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_state_take(device_a, NULL));
    TEST_ASSERT_NULL(state);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_state_take(device_a, &state));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_state_restore(NULL, state));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_state_restore(device_a, NULL));
    fsim_device_state_free(NULL);
}

void test_restore_refuses_a_state_taken_from_a_different_geometry(void)
{
    static const struct fsim_geometry other_geometry = {8U, 3U, 1U, 1U};
    struct fsim_device *other = NULL;

    create_devices();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_state_take(device_a, &state));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&other_geometry, &fsim_profile_generic_nor, &other));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT, fsim_device_state_restore(other, state));
    fsim_device_destroy(other);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_restored_device_reads_the_bytes_and_counts_of_the_moment_copied);
    RUN_TEST(test_restored_device_continues_as_a_device_that_never_ran_the_later_operations);
    RUN_TEST(test_copy_and_restore_refuse_null_arguments);
    RUN_TEST(test_restore_refuses_a_state_taken_from_a_different_geometry);
    return UNITY_END();
}
