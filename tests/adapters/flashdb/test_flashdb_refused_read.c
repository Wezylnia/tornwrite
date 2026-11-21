/* The port read of the FlashDB adapter when the read is refused. The library does not check the
 * status of its header reads, so a refused read must leave defined bytes in the buffer: the adapter
 * fills the buffer with zeros. The tests refuse a read by a power cut that fires on it, by a read
 * after the power loss, by a read beyond the device and by a negative offset. Statuses that no test
 * returns: none. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashdb_kv/flashdb_kv.h>
#include <flashsim/flashsim.h>
#include <unity.h>

#include "flashdb_kv_internal.h"

/* The buffer of a refused read: four words, with the bytes that the test puts there first. */
#define READ_WORDS  4U
#define STORED_WORD 0xA5A5A5A5U

/* The device of the tests: 16 sectors of 4096 bytes, so that its size is 65536 bytes. */
#define SECTOR_SIZE_BYTES 4096U
#define SECTOR_COUNT      16U
#define DEVICE_BYTES      65536U

/* The status of a refused read of the FAL callback. */
#define FAL_READ_REFUSED (-1)

static struct fsim_device *test_device = NULL;
static struct flashdb_kv *test_adapter = NULL;

void setUp(void)
{
}

void tearDown(void)
{
    flashdb_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Creates a device and an adapter bound to it. */
static void create_adapter(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = SECTOR_SIZE_BYTES,
                                           .sector_count = SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(FLASHDB_KV_STATUS_OK, flashdb_kv_create(test_device, &test_adapter));
}

/* Fills the buffer with the stored word, so that a read that leaves it unchanged is visible. */
static void store_pattern(uint32_t *buffer)
{
    for (size_t index = 0U; index < READ_WORDS; ++index) {
        buffer[index] = STORED_WORD;
    }
}

/* Asserts that every word of the buffer is zero. */
static void assert_buffer_is_zero(const uint32_t *buffer)
{
    for (size_t index = 0U; index < READ_WORDS; ++index) {
        TEST_ASSERT_EQUAL_UINT32(0U, buffer[index]);
    }
}

/* Arms a power cut on the next counted operation, which the read is, and refuses the first read
 * with the cut. The buffer is zero and the device is interrupted. */
static void test_read_refused_by_power_cut_zero_fills_buffer(void)
{
    uint32_t buffer[READ_WORDS];
    struct choice_driver *choices = NULL;
    struct fsim_stats stats = {0U, 0U};
    bool interrupted = false;

    create_adapter();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(FAL_READ_REFUSED,
                          flashdb_fal_read(0L, (uint8_t *)buffer, sizeof(buffer)));
    assert_buffer_is_zero(buffer);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(test_device, &interrupted));
    TEST_ASSERT_TRUE(interrupted);
    choice_driver_destroy(choices);
}

/* After the power loss, a read is refused as interrupted, and its buffer is zero as well. */
static void test_read_after_power_loss_zero_fills_buffer(void)
{
    uint32_t buffer[READ_WORDS];
    struct choice_driver *choices = NULL;
    struct fsim_stats stats = {0U, 0U};

    create_adapter();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    TEST_ASSERT_EQUAL_INT(FAL_READ_REFUSED,
                          flashdb_fal_read(0L, (uint8_t *)buffer, sizeof(buffer)));
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(FAL_READ_REFUSED,
                          flashdb_fal_read(0L, (uint8_t *)buffer, sizeof(buffer)));
    assert_buffer_is_zero(buffer);
    choice_driver_destroy(choices);
}

/* A read that starts at the end of the device is refused by the range check, and its buffer is
 * zero. */
static void test_read_beyond_device_zero_fills_buffer(void)
{
    uint32_t buffer[READ_WORDS];

    create_adapter();
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(FAL_READ_REFUSED,
                          flashdb_fal_read((long)DEVICE_BYTES, (uint8_t *)buffer, sizeof(buffer)));
    assert_buffer_is_zero(buffer);
}

/* A negative offset is refused before the device is reached, and its buffer is zero. */
static void test_read_at_negative_offset_zero_fills_buffer(void)
{
    uint32_t buffer[READ_WORDS];

    create_adapter();
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(FAL_READ_REFUSED,
                          flashdb_fal_read(-1L, (uint8_t *)buffer, sizeof(buffer)));
    assert_buffer_is_zero(buffer);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_read_refused_by_power_cut_zero_fills_buffer);
    RUN_TEST(test_read_after_power_loss_zero_fills_buffer);
    RUN_TEST(test_read_beyond_device_zero_fills_buffer);
    RUN_TEST(test_read_at_negative_offset_zero_fills_buffer);
    return UNITY_END();
}
