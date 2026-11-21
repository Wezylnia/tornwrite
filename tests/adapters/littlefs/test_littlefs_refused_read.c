/* The read callback of the LittleFS adapter when the read is refused. A refused read must leave
 * defined bytes in the buffer, so the callback fills the buffer with zeros. The tests refuse a read
 * by a power cut that fires on it, by a read after the power loss, by a block past the store, and
 * by a range that starts inside a block and ends past it. Statuses that no test returns: none. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <lfs.h>
#include <littlefs_kv/littlefs_kv.h>
#include <unity.h>

#include "littlefs_kv_internal.h"

/* The buffer of a refused read: 16 bytes, with the bytes that the test puts there first. */
#define READ_BYTES  16U
#define STORED_BYTE 0xA5U

/* The store of the tests: 8 blocks of 256 bytes, read and programmed 16 bytes at a time. */
#define BLOCK_BYTES 256U
#define BLOCK_COUNT 8U

static struct fsim_device *test_device = NULL;
static struct lfs_kv *test_adapter = NULL;

void setUp(void)
{
}

void tearDown(void)
{
    lfs_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Creates a device and a store on it. */
static void create_store(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = BLOCK_BYTES,
                                           .sector_count = BLOCK_COUNT,
                                           .read_unit_bytes = 16U,
                                           .program_unit_bytes = 16U};
    const struct lfs_kv_geometry lfs_geometry = {.block_size_bytes = BLOCK_BYTES,
                                                 .block_count = BLOCK_COUNT,
                                                 .read_size_bytes = 16U,
                                                 .program_size_bytes = 16U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(LFS_KV_STATUS_OK,
                          lfs_kv_create(test_device, &lfs_geometry, &test_adapter));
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
    struct lfs_config config = {0};
    struct choice_driver *choices = NULL;
    struct fsim_stats stats = {0U, 0U};
    bool interrupted = false;

    create_store();
    config.context = test_adapter;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(LFS_ERR_IO, lfs_kv_read_block(&config, 0U, 0U, buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(test_device, &interrupted));
    TEST_ASSERT_TRUE(interrupted);
    choice_driver_destroy(choices);
}

/* After the power loss, a read is refused as interrupted, and its buffer is zero as well. */
static void test_read_after_power_loss_zero_fills_buffer(void)
{
    uint8_t buffer[READ_BYTES];
    struct lfs_config config = {0};
    struct choice_driver *choices = NULL;
    struct fsim_stats stats = {0U, 0U};

    create_store();
    config.context = test_adapter;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    TEST_ASSERT_EQUAL_INT(LFS_ERR_IO, lfs_kv_read_block(&config, 0U, 0U, buffer, READ_BYTES));
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(LFS_ERR_IO, lfs_kv_read_block(&config, 0U, 0U, buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
    choice_driver_destroy(choices);
}

/* A read of a block past the store is refused by the address check, and its buffer is zero. */
static void test_read_beyond_store_zero_fills_buffer(void)
{
    uint8_t buffer[READ_BYTES];
    struct lfs_config config = {0};

    create_store();
    config.context = test_adapter;
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(LFS_ERR_INVAL,
                          lfs_kv_read_block(&config, BLOCK_COUNT, 0U, buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
}

/* A read that starts inside a block and ends past it is refused as a whole, and every byte of its
 * buffer is zero, including the bytes whose addresses lie inside the block. */
static void test_read_crossing_block_end_zero_fills_whole_buffer(void)
{
    uint8_t buffer[READ_BYTES];
    struct lfs_config config = {0};

    create_store();
    config.context = test_adapter;
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(LFS_ERR_INVAL,
                          lfs_kv_read_block(&config, 0U, BLOCK_BYTES - 8U, buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_read_refused_by_power_cut_zero_fills_buffer);
    RUN_TEST(test_read_after_power_loss_zero_fills_buffer);
    RUN_TEST(test_read_beyond_store_zero_fills_buffer);
    RUN_TEST(test_read_crossing_block_end_zero_fills_whole_buffer);
    return UNITY_END();
}
