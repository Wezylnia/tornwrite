/* The partition read of the ESP-IDF NVS adapter when the read is refused. A refused read must leave
 * defined bytes in the destination, so the read fills it with zeros. The tests refuse a read by a
 * power cut that fires on it, by a read after the power loss, by a range that ends past the
 * partition, and by an offset past the partition. Statuses that no test returns: none. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <choice/choice.h>
#include <esp_idf_nvs_kv/partition.h>
#include <flashsim/flashsim.h>
#include <spi_flash_mmap.h>
#include <unity.h>

/* The buffer of a refused read: 16 bytes, with the bytes that the test puts there first. */
#define READ_BYTES  16U
#define STORED_BYTE 0xA5U

/* The device of the tests: 4 sectors of 4096 bytes, so that the partition is 16384 bytes. */
#define SECTOR_SIZE_BYTES 4096U
#define SECTOR_COUNT      4U
#define PARTITION_BYTES   16384U

static struct fsim_device *test_device = NULL;
static const esp_partition_t *test_partition = NULL;

void setUp(void)
{
}

void tearDown(void)
{
    esp_idf_nvs_partition_unbind(test_partition);
    test_partition = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

/* Creates a device and binds it as the partition. */
static void bind_partition(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = SECTOR_SIZE_BYTES,
                                           .sector_count = SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_PARTITION_STATUS_OK,
                          esp_idf_nvs_partition_bind(test_device, &test_partition));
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

    bind_partition();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_FLASH_OP_FAIL,
                          esp_partition_read(test_partition, 0U, buffer, READ_BYTES));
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

    bind_partition();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK, choice_create_prefix(NULL, 0U, &choices));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_arm_clean_cut(
                                              test_device, stats.operation_count + 1U, choices));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_FLASH_OP_FAIL,
                          esp_partition_read(test_partition, 0U, buffer, READ_BYTES));
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_FLASH_OP_FAIL,
                          esp_partition_read(test_partition, 0U, buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
    choice_driver_destroy(choices);
}

/* A range that starts inside the partition and ends past it is refused as a whole, and every byte
 * of its buffer is zero, including the bytes whose addresses lie inside the partition. */
static void test_read_crossing_partition_end_zero_fills_whole_buffer(void)
{
    uint8_t buffer[READ_BYTES];

    bind_partition();
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(
        ESP_ERR_INVALID_SIZE,
        esp_partition_read(test_partition, PARTITION_BYTES - 8U, buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
}

/* An offset past the partition is refused by the range check, and its buffer is zero. */
static void test_read_offset_past_partition_zero_fills_buffer(void)
{
    uint8_t buffer[READ_BYTES];

    bind_partition();
    store_pattern(buffer);
    TEST_ASSERT_EQUAL_INT(
        ESP_ERR_INVALID_ARG,
        esp_partition_read(test_partition, PARTITION_BYTES + 1U, buffer, READ_BYTES));
    assert_buffer_is_zero(buffer);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_read_refused_by_power_cut_zero_fills_buffer);
    RUN_TEST(test_read_after_power_loss_zero_fills_buffer);
    RUN_TEST(test_read_crossing_partition_end_zero_fills_whole_buffer);
    RUN_TEST(test_read_offset_past_partition_zero_fills_buffer);
    return UNITY_END();
}
