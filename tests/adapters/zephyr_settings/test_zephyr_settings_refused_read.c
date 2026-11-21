/* The flash area read of the Zephyr settings adapter when the read is refused. A refused read must
 * leave defined bytes in the destination, so the read fills it with zeros. The tests refuse a read
 * by a power cut that fires on it, by a read after the power loss, by an offset at the end of the
 * area, and by a range that starts inside the area and ends past it. Statuses that no test returns:
 * the read-budget stop, which abandons the library call and reaches the budget only after 16000000
 * reads of one call, so no test reaches it here. */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <unity.h>

#include "settings_flash.h"

/* The buffer of a refused read: 16 bytes, with the bytes that the test puts there first. */
#define READ_BYTES  16U
#define STORED_BYTE 0xA5U

/* The device of the tests: 4 sectors of 4096 bytes, so that the area is 16384 bytes. */
#define SECTOR_SIZE_BYTES 4096U
#define SECTOR_COUNT      4U
#define DEVICE_BYTES      16384U

static struct fsim_device *test_flash = NULL;
static struct device test_device;
static const struct flash_area *test_area = NULL;

void setUp(void)
{
}

void tearDown(void)
{
    settings_flash_unbind(&test_device);
    test_area = NULL;
    fsim_device_destroy(test_flash);
    test_flash = NULL;
}

/* Creates a simulated flash, binds the device of the settings adapter over it, and opens its area.
 */
static void create_area(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = SECTOR_SIZE_BYTES,
                                           .sector_count = SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_flash));
    TEST_ASSERT_TRUE(settings_flash_device_init(test_flash, &test_device));
    TEST_ASSERT_TRUE(settings_flash_bind(&test_device));
    TEST_ASSERT_EQUAL_INT(0, flash_area_open(test_device.area.fa_id, &test_area));
}

/* Fills the buffer with the stored byte, so that a read that leaves it unchanged is visible. */
static void store_pattern(uint8_t *buffer)
{
    for (size_t index = 0U; index < READ_BYTES; ++index) {
        buffer[index] = STORED_BYTE;
    }
}

/* Asserts that every byte of the buffer is zero. */
static void assert_buffer_is_zero(const uint8_t *buffer)
{
    for (size_t index = 0U; index < READ_BYTES; ++index) {
        TEST_ASSERT_EQUAL_UINT8(0U, buffer[index]);
    }
}

/* Arms a power cut on the next counted operation, which the read is, and refuses the first read
 * with the cut. The buffer is zero and the device is interrupted. */
static void test_read_refused_by_power_cut_zero_fills_buffer(void)
{
    uint8_t buffer[READ_BYTES];
    struct choice_driver *choices = NULL;
    struct fsim_stats stats = {0U, 0U};
    bool interrupted = false;

    create_area();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_flash, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_arm_clean_cut(test_flash, stats.operation_count + 1U, choices));
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(-EIO, flash_area_read(test_area, 0, buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(test_flash, &interrupted));
    TEST_ASSERT_TRUE(interrupted);
    choice_driver_destroy(choices);
}

/* After the power loss, a read is refused as interrupted, and its buffer is zero as well. */
static void test_read_after_power_loss_zero_fills_buffer(void)
{
    uint8_t buffer[READ_BYTES];
    struct choice_driver *choices = NULL;
    struct fsim_stats stats = {0U, 0U};

    create_area();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_flash, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK, fsim_device_arm_clean_cut(test_flash, stats.operation_count + 1U, choices));
    TEST_ASSERT_EQUAL_INT(-EIO, flash_area_read(test_area, 0, buffer, READ_BYTES));
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(-EIO, flash_area_read(test_area, 0, buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
    choice_driver_destroy(choices);
}

/* A read at the end of the area is refused by the range check, and its buffer is zero. */
static void test_read_at_area_end_zero_fills_buffer(void)
{
    uint8_t buffer[READ_BYTES];

    create_area();
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(-EINVAL, flash_area_read(test_area, DEVICE_BYTES, buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
}

/* A range that starts inside the area and ends past it is refused as a whole, and every byte of its
 * buffer is zero, including the bytes whose addresses lie inside the area. */
static void test_read_crossing_area_end_zero_fills_whole_buffer(void)
{
    uint8_t buffer[READ_BYTES];

    create_area();
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(-EINVAL,
                          flash_area_read(test_area, DEVICE_BYTES - 8, buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_read_refused_by_power_cut_zero_fills_buffer);
    RUN_TEST(test_read_after_power_loss_zero_fills_buffer);
    RUN_TEST(test_read_at_area_end_zero_fills_buffer);
    RUN_TEST(test_read_crossing_area_end_zero_fills_whole_buffer);
    return UNITY_END();
}
