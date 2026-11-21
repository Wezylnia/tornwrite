/* The partition shim of the ESP-IDF NVS adapter: the binding, and the partition calls that NVS
 * makes. The expected statuses are those of the host partition implementation of ESP-IDF
 * (components/esp_partition/partition_linux.c). A device of more than UINT32_MAX bytes, which
 * esp_idf_nvs_partition_bind refuses, is not tested: the simulator would have to allocate 4 GiB. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <choice/choice.h>
#include <esp_idf_nvs_kv/partition.h>
#include <flashsim/flashsim.h>
#include <spi_flash_mmap.h>
#include <unity.h>

/* The device of the tests: 4 sectors of 4096 bytes, 16384 bytes in all. */
#define TEST_SECTOR_COUNT      4U
#define TEST_PARTITION_BYTES   16384U
#define TEST_SECTOR_BYTES      4096U
#define TEST_LAST_SECTOR_BYTE  12288U
#define TEST_TWO_SECTORS_BYTES 8192U

static struct fsim_device *test_device;
static struct choice_driver *test_choices;
static const esp_partition_t *test_partition;

void setUp(void)
{
}

void tearDown(void)
{
    esp_idf_nvs_partition_unbind(test_partition);
    test_partition = NULL;
    choice_driver_destroy(test_choices);
    test_choices = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

static struct fsim_device *create_device(size_t sector_size_bytes, size_t read_unit_bytes,
                                         size_t program_unit_bytes)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = sector_size_bytes,
                                           .sector_count = TEST_SECTOR_COUNT,
                                           .read_unit_bytes = read_unit_bytes,
                                           .program_unit_bytes = program_unit_bytes};
    struct fsim_device *device = NULL;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    return device;
}

static void bind_test_device(void)
{
    test_device = create_device(TEST_SECTOR_BYTES, 1U, 1U);
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_PARTITION_STATUS_OK,
                          esp_idf_nvs_partition_bind(test_device, &test_partition));
}

/* Arms a clean cut before the next flash operation of the test device. */
static void cut_before_the_next_operation(void)
{
    static const uint32_t cut_before_the_operation[] = {0U};
    struct fsim_stats stats = {0U, 0U};
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(test_device, &stats));
    TEST_ASSERT_EQUAL_INT(CHOICE_STATUS_OK,
                          choice_create_replay(cut_before_the_operation, 1U, &test_choices));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        fsim_device_arm_clean_cut(test_device, stats.operation_count + 1U, test_choices));
}

static void test_bind_describes_the_whole_device_as_the_nvs_data_partition(void)
{
    bind_test_device();
    TEST_ASSERT_NOT_NULL(test_partition);
    TEST_ASSERT_NULL(test_partition->flash_chip);
    TEST_ASSERT_EQUAL_INT(ESP_PARTITION_TYPE_DATA, test_partition->type);
    TEST_ASSERT_EQUAL_INT(ESP_PARTITION_SUBTYPE_DATA_NVS, test_partition->subtype);
    TEST_ASSERT_EQUAL_UINT32(0U, test_partition->address);
    TEST_ASSERT_EQUAL_UINT32(TEST_PARTITION_BYTES, test_partition->size);
    TEST_ASSERT_EQUAL_UINT32(TEST_SECTOR_BYTES, test_partition->erase_size);
    TEST_ASSERT_EQUAL_STRING("nvs", test_partition->label);
    TEST_ASSERT_FALSE(test_partition->encrypted);
    TEST_ASSERT_FALSE(test_partition->readonly);
}

static void test_bind_refuses_a_second_device_until_the_first_is_unbound(void)
{
    struct fsim_device *second = NULL;
    const esp_partition_t *second_partition = NULL;

    bind_test_device();
    second = create_device(TEST_SECTOR_BYTES, 1U, 1U);
    second_partition = test_partition;
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_PARTITION_STATUS_BUSY,
                          esp_idf_nvs_partition_bind(second, &second_partition));
    TEST_ASSERT_NULL(second_partition);
    esp_idf_nvs_partition_unbind(NULL);
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_PARTITION_STATUS_BUSY,
                          esp_idf_nvs_partition_bind(second, &second_partition));
    esp_idf_nvs_partition_unbind(test_partition);
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_PARTITION_STATUS_OK,
                          esp_idf_nvs_partition_bind(second, &second_partition));
    TEST_ASSERT_EQUAL_PTR(
        second_partition,
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs"));
    esp_idf_nvs_partition_unbind(second_partition);
    fsim_device_destroy(second);
    test_partition = NULL;
}

static void test_bind_refuses_a_null_argument_and_a_device_that_nvs_cannot_use(void)
{
    const esp_partition_t *partition = NULL;
    struct fsim_device *half_sectors = create_device(TEST_SECTOR_BYTES / 2U, 1U, 1U);
    struct fsim_device *word_reads = create_device(TEST_SECTOR_BYTES, 4U, 4U);
    struct fsim_device *word_programs = create_device(TEST_SECTOR_BYTES, 1U, 4U);

    test_device = create_device(TEST_SECTOR_BYTES, 1U, 1U);
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_PARTITION_STATUS_INVALID_ARGUMENT,
                          esp_idf_nvs_partition_bind(NULL, &partition));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_PARTITION_STATUS_INVALID_ARGUMENT,
                          esp_idf_nvs_partition_bind(test_device, NULL));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_PARTITION_STATUS_INVALID_ARGUMENT,
                          esp_idf_nvs_partition_bind(half_sectors, &partition));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_PARTITION_STATUS_INVALID_ARGUMENT,
                          esp_idf_nvs_partition_bind(word_reads, &partition));
    TEST_ASSERT_EQUAL_INT(ESP_IDF_NVS_PARTITION_STATUS_INVALID_ARGUMENT,
                          esp_idf_nvs_partition_bind(word_programs, &partition));
    TEST_ASSERT_NULL(partition);
    TEST_ASSERT_NULL(
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs"));
    fsim_device_destroy(half_sectors);
    fsim_device_destroy(word_reads);
    fsim_device_destroy(word_programs);
}

static void test_find_first_returns_the_bound_partition_for_its_type_subtype_and_label(void)
{
    TEST_ASSERT_NULL(
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs"));
    bind_test_device();
    TEST_ASSERT_EQUAL_PTR(
        test_partition,
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs"));
    TEST_ASSERT_EQUAL_PTR(
        test_partition,
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, NULL));
    TEST_ASSERT_NULL(esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                              ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs_keys"));
    TEST_ASSERT_NULL(
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "nv"));
    TEST_ASSERT_NULL(esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                              ESP_PARTITION_SUBTYPE_DATA_NVS_KEYS, "nvs"));
    TEST_ASSERT_NULL(
        esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs"));
}

static void test_main_flash_sector_size_is_the_esp_idf_sector_size(void)
{
    TEST_ASSERT_EQUAL_UINT32(4096U, esp_partition_get_main_flash_sector_size());
}

/* A write programs the bytes over the erased flash, and both reads return them. */
static void test_write_then_read_returns_the_written_bytes(void)
{
    static const uint8_t written[] = {0x12U, 0x34U, 0x56U, 0x78U, 0x9AU};
    uint8_t read_back[sizeof(written)] = {0U};
    uint8_t read_raw_back[sizeof(written)] = {0U};

    bind_test_device();
    TEST_ASSERT_EQUAL_INT(ESP_OK,
                          esp_partition_write(test_partition, 4097U, written, sizeof(written)));
    TEST_ASSERT_EQUAL_INT(ESP_OK,
                          esp_partition_read(test_partition, 4097U, read_back, sizeof(read_back)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(written, read_back, sizeof(written));
    TEST_ASSERT_EQUAL_INT(ESP_OK, esp_partition_read_raw(test_partition, 4097U, read_raw_back,
                                                         sizeof(read_raw_back)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(written, read_raw_back, sizeof(written));
}

/* A raw write programs as a write does: NOR flash clears bits only, so 0x3C over 0xF0 reads 0x30.
 */
static void test_write_raw_clears_bits_as_nor_flash_does(void)
{
    static const uint8_t first[] = {0xF0U, 0x0FU};
    static const uint8_t second[] = {0x3CU, 0x3CU};
    static const uint8_t expected[] = {0x30U, 0x0CU};
    uint8_t read_back[sizeof(expected)] = {0U};

    bind_test_device();
    TEST_ASSERT_EQUAL_INT(ESP_OK,
                          esp_partition_write_raw(test_partition, 100U, first, sizeof(first)));
    TEST_ASSERT_EQUAL_INT(ESP_OK,
                          esp_partition_write_raw(test_partition, 100U, second, sizeof(second)));
    TEST_ASSERT_EQUAL_INT(ESP_OK,
                          esp_partition_read(test_partition, 100U, read_back, sizeof(read_back)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, read_back, sizeof(expected));
}

/* Erasing the second sector returns its bytes to 0xFF and leaves the last byte of the first
 * sector programmed. */
static void test_erase_range_erases_whole_sectors_only(void)
{
    static const uint8_t zeros[2] = {0x00U, 0x00U};
    uint8_t read_back[2] = {0U};

    bind_test_device();
    TEST_ASSERT_EQUAL_INT(ESP_OK, esp_partition_write(test_partition, 4095U, zeros, sizeof(zeros)));
    TEST_ASSERT_EQUAL_INT(ESP_OK,
                          esp_partition_erase_range(test_partition, 4096U, TEST_SECTOR_BYTES));
    TEST_ASSERT_EQUAL_INT(ESP_OK,
                          esp_partition_read(test_partition, 4095U, read_back, sizeof(read_back)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(((const uint8_t[]){0x00U, 0xFFU}), read_back, sizeof(read_back));
}

/* Erasing every sector at once returns the last byte of the partition to 0xFF. */
static void test_erase_range_of_the_whole_partition_erases_its_last_sector(void)
{
    static const uint8_t zero[1] = {0x00U};
    uint8_t read_back[1] = {0U};

    bind_test_device();
    TEST_ASSERT_EQUAL_INT(
        ESP_OK, esp_partition_write(test_partition, TEST_PARTITION_BYTES - 1U, zero, sizeof(zero)));
    TEST_ASSERT_EQUAL_INT(ESP_OK,
                          esp_partition_erase_range(test_partition, 0U, TEST_PARTITION_BYTES));
    TEST_ASSERT_EQUAL_INT(ESP_OK, esp_partition_read(test_partition, TEST_PARTITION_BYTES - 1U,
                                                     read_back, sizeof(read_back)));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_back[0]);
}

/* The bounds of a read: a range may end at the end of the partition and no further, and may start
 * at the end only with a length of zero. */
static void test_read_accepts_a_range_up_to_the_end_of_the_partition(void)
{
    uint8_t buffer[2] = {0U};
    uint8_t oversized[TEST_PARTITION_BYTES + 1U] = {0U};

    bind_test_device();
    TEST_ASSERT_EQUAL_INT(
        ESP_OK, esp_partition_read(test_partition, TEST_PARTITION_BYTES - 1U, buffer, 1U));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, buffer[0]);
    TEST_ASSERT_EQUAL_INT(ESP_OK,
                          esp_partition_read(test_partition, TEST_PARTITION_BYTES, buffer, 0U));
    TEST_ASSERT_EQUAL_INT(
        ESP_ERR_INVALID_SIZE,
        esp_partition_read(test_partition, TEST_PARTITION_BYTES - 1U, buffer, 2U));
    TEST_ASSERT_EQUAL_INT(
        ESP_ERR_INVALID_ARG,
        esp_partition_read(test_partition, TEST_PARTITION_BYTES + 1U, buffer, 0U));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_SIZE, esp_partition_read(test_partition, 0U, oversized,
                                                                   TEST_PARTITION_BYTES + 1U));
}

static void test_write_accepts_a_range_up_to_the_end_of_the_partition(void)
{
    static const uint8_t zeros[2] = {0x00U, 0x00U};
    uint8_t read_back[1] = {0xAAU};

    bind_test_device();
    TEST_ASSERT_EQUAL_INT(
        ESP_OK, esp_partition_write(test_partition, TEST_PARTITION_BYTES - 1U, zeros, 1U));
    TEST_ASSERT_EQUAL_INT(ESP_OK,
                          esp_partition_write(test_partition, TEST_PARTITION_BYTES, zeros, 0U));
    TEST_ASSERT_EQUAL_INT(
        ESP_ERR_INVALID_SIZE,
        esp_partition_write(test_partition, TEST_PARTITION_BYTES - 1U, zeros, 2U));
    TEST_ASSERT_EQUAL_INT(
        ESP_ERR_INVALID_ARG,
        esp_partition_write(test_partition, TEST_PARTITION_BYTES + 1U, zeros, 0U));
    TEST_ASSERT_EQUAL_INT(ESP_OK, esp_partition_read(test_partition, TEST_PARTITION_BYTES - 1U,
                                                     read_back, sizeof(read_back)));
    TEST_ASSERT_EQUAL_HEX8(0x00U, read_back[0]);
}

static void test_erase_range_refuses_a_range_that_is_not_whole_sectors_of_the_partition(void)
{
    bind_test_device();
    TEST_ASSERT_EQUAL_INT(ESP_OK,
                          esp_partition_erase_range(test_partition, TEST_PARTITION_BYTES, 0U));
    TEST_ASSERT_EQUAL_INT(ESP_OK, esp_partition_erase_range(test_partition, TEST_LAST_SECTOR_BYTE,
                                                            TEST_SECTOR_BYTES));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG,
                          esp_partition_erase_range(test_partition, 1U, TEST_SECTOR_BYTES));
    TEST_ASSERT_EQUAL_INT(
        ESP_ERR_INVALID_ARG,
        esp_partition_erase_range(test_partition, TEST_PARTITION_BYTES + 4096U, 0U));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_SIZE,
                          esp_partition_erase_range(test_partition, 0U, TEST_SECTOR_BYTES - 1U));
    TEST_ASSERT_EQUAL_INT(
        ESP_ERR_INVALID_SIZE,
        esp_partition_erase_range(test_partition, TEST_LAST_SECTOR_BYTE, TEST_TWO_SECTORS_BYTES));
}

/* A partition other than the bound one, a NULL partition and a NULL buffer with a length are
 * refused before the flash is touched: the byte stays erased. */
static void test_calls_refuse_a_foreign_partition_and_a_null_buffer(void)
{
    static const uint8_t zero[1] = {0x00U};
    uint8_t read_back[1] = {0U};
    esp_partition_t foreign;

    bind_test_device();
    memcpy(&foreign, test_partition, sizeof(foreign));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, esp_partition_write(&foreign, 0U, zero, 1U));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, esp_partition_write(NULL, 0U, zero, 1U));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, esp_partition_write(test_partition, 0U, NULL, 1U));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, esp_partition_read(&foreign, 0U, read_back, 1U));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, esp_partition_read(NULL, 0U, read_back, 1U));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, esp_partition_read(test_partition, 0U, NULL, 1U));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG,
                          esp_partition_erase_range(&foreign, 0U, TEST_SECTOR_BYTES));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG,
                          esp_partition_erase_range(NULL, 0U, TEST_SECTOR_BYTES));
    TEST_ASSERT_EQUAL_INT(ESP_OK, esp_partition_read(test_partition, 0U, read_back, 1U));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_back[0]);
}

/* After unbinding, the partition is no longer the shim's, so its calls are refused. */
static void test_calls_refuse_the_partition_after_it_is_unbound(void)
{
    uint8_t read_back[1] = {0U};
    const esp_partition_t *unbound = NULL;

    bind_test_device();
    unbound = test_partition;
    esp_idf_nvs_partition_unbind(test_partition);
    test_partition = NULL;
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, esp_partition_read(unbound, 0U, read_back, 1U));
}

static void test_read_reports_a_flash_failure_when_the_power_is_cut(void)
{
    uint8_t read_back[1] = {0x5AU};

    bind_test_device();
    cut_before_the_next_operation();
    TEST_ASSERT_EQUAL_INT(ESP_ERR_FLASH_OP_FAIL,
                          esp_partition_read(test_partition, 0U, read_back, sizeof(read_back)));
}

/* The cut write changes nothing: after the device is reopened the byte is still erased. */
static void test_write_reports_a_flash_failure_when_the_power_is_cut(void)
{
    static const uint8_t zero[1] = {0x00U};
    uint8_t read_back[1] = {0U};

    bind_test_device();
    cut_before_the_next_operation();
    TEST_ASSERT_EQUAL_INT(ESP_ERR_FLASH_OP_FAIL,
                          esp_partition_write(test_partition, 0U, zero, sizeof(zero)));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_reopen(test_device));
    TEST_ASSERT_EQUAL_INT(ESP_OK,
                          esp_partition_read(test_partition, 0U, read_back, sizeof(read_back)));
    TEST_ASSERT_EQUAL_HEX8(0xFFU, read_back[0]);
}

static void test_erase_range_reports_a_flash_failure_when_the_power_is_cut(void)
{
    bind_test_device();
    cut_before_the_next_operation();
    TEST_ASSERT_EQUAL_INT(ESP_ERR_FLASH_OP_FAIL,
                          esp_partition_erase_range(test_partition, 0U, TEST_SECTOR_BYTES));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_bind_describes_the_whole_device_as_the_nvs_data_partition);
    RUN_TEST(test_bind_refuses_a_second_device_until_the_first_is_unbound);
    RUN_TEST(test_bind_refuses_a_null_argument_and_a_device_that_nvs_cannot_use);
    RUN_TEST(test_find_first_returns_the_bound_partition_for_its_type_subtype_and_label);
    RUN_TEST(test_main_flash_sector_size_is_the_esp_idf_sector_size);
    RUN_TEST(test_write_then_read_returns_the_written_bytes);
    RUN_TEST(test_write_raw_clears_bits_as_nor_flash_does);
    RUN_TEST(test_erase_range_erases_whole_sectors_only);
    RUN_TEST(test_erase_range_of_the_whole_partition_erases_its_last_sector);
    RUN_TEST(test_read_accepts_a_range_up_to_the_end_of_the_partition);
    RUN_TEST(test_write_accepts_a_range_up_to_the_end_of_the_partition);
    RUN_TEST(test_erase_range_refuses_a_range_that_is_not_whole_sectors_of_the_partition);
    RUN_TEST(test_calls_refuse_a_foreign_partition_and_a_null_buffer);
    RUN_TEST(test_calls_refuse_the_partition_after_it_is_unbound);
    RUN_TEST(test_read_reports_a_flash_failure_when_the_power_is_cut);
    RUN_TEST(test_write_reports_a_flash_failure_when_the_power_is_cut);
    RUN_TEST(test_erase_range_reports_a_flash_failure_when_the_power_is_cut);
    return UNITY_END();
}
