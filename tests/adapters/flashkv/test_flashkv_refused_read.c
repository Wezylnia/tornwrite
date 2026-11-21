/* The read port of the FlashKV adapter when the read is refused. A refused read must leave defined
 * bytes in the buffer, so the port fills the buffer with zeros. The tests refuse a read by a power
 * cut that fires on it, by a read after the power loss, by a read beyond the device, and by a read
 * that starts inside the device and ends past it. Statuses that no test returns: none. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/flashsim.h>
#include <unity.h>

/* The buffer of a refused read: 16 bytes, with the bytes that the test puts there first. */
#define READ_BYTES  16U
#define STORED_BYTE 0xA5U

/* The device of the tests: 16 sectors of 4096 bytes, so that its size is 65536 bytes. */
#define SECTOR_SIZE_BYTES 4096U
#define SECTOR_COUNT      16U
#define DEVICE_BYTES      65536U

static struct fsim_device *test_device = NULL;
static struct fkv_flash_port test_port = {0};

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Creates a device and the port bound to it. */
static void create_port(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = SECTOR_SIZE_BYTES,
                                           .sector_count = SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(test_device, &test_port));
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

    create_port();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR,
                          (int)test_port.read(test_port.context, 0U, buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_is_interrupted(test_device, &interrupted));
    TEST_ASSERT_TRUE(interrupted);
    choice_driver_destroy(choices);
}

/* After the power loss, a read is refused as interrupted, and its buffer is zero as well. */
static void test_read_after_power_loss_zero_fills_buffer(void)
{
    uint8_t buffer[READ_BYTES];
    struct choice_driver *choices = NULL;
    struct fsim_stats stats = {0U, 0U};

    create_port();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR,
                          (int)test_port.read(test_port.context, 0U, buffer, READ_BYTES));
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR,
                          (int)test_port.read(test_port.context, 0U, buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
    choice_driver_destroy(choices);
}

/* A read that starts at the end of the device is refused by the device, and its buffer is zero. */
static void test_read_beyond_device_zero_fills_buffer(void)
{
    uint8_t buffer[READ_BYTES];

    create_port();
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR,
                          (int)test_port.read(test_port.context, DEVICE_BYTES, buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
}

/* A read that starts inside the device and ends past it is refused as a whole, and every byte of
 * its buffer is zero, including the bytes whose addresses lie inside the device. */
static void test_read_crossing_device_end_zero_fills_whole_buffer(void)
{
    uint8_t buffer[READ_BYTES];

    create_port();
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(FKV_PORT_ERROR, (int)test_port.read(test_port.context, DEVICE_BYTES - 8U,
                                                              buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_read_refused_by_power_cut_zero_fills_buffer);
    RUN_TEST(test_read_after_power_loss_zero_fills_buffer);
    RUN_TEST(test_read_beyond_device_zero_fills_buffer);
    RUN_TEST(test_read_crossing_device_end_zero_fills_whole_buffer);
    return UNITY_END();
}
