#include <stddef.h>
#include <stdint.h>

#include <flashsim/board.h>
#include <flashsim/flashsim.h>
#include <unity.h>

#include "flash_image_bit_flip.h"

/* The tests use a device of two sectors of eight bytes, programmed with one pattern of sixteen
 * bytes. Their scratch image is written in the test directory. NO_MEMORY is not tested: the image
 * buffer fails to allocate only when the host is out of memory, and no input reaches that. A
 * failing call gets an output that holds the source device, so the test sees the output cleared. */

#define BIT_FLIP_SECTOR_SIZE_BYTES 8U
#define BIT_FLIP_SECTOR_COUNT      2U
#define BIT_FLIP_FLASH_BYTES       16U
#define BIT_FLIP_IMAGE_PATH        "flash-image-bit-flip.bin"

static const uint8_t programmed_pattern[BIT_FLIP_FLASH_BYTES] = {
    0x5AU, 0xA5U, 0x0FU, 0xF0U, 0x00U, 0xFFU, 0x3CU, 0xC3U,
    0x81U, 0x7EU, 0x12U, 0x34U, 0x56U, 0x78U, 0x9AU, 0xBCU,
};

static struct fsim_device *source_device;
static struct fsim_device *flipped_device;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(source_device);
    fsim_device_destroy(flipped_device);
    source_device = NULL;
    flipped_device = NULL;
}

/* Creates the source device and programs the pattern at address zero. */
static void create_source_device(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = BIT_FLIP_SECTOR_SIZE_BYTES,
                                           .sector_count = BIT_FLIP_SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &source_device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_program(source_device, 0U, programmed_pattern,
                                                       sizeof(programmed_pattern)));
}

/* Reads every flash byte of device and compares them with expected. */
static void expect_flash(struct fsim_device *device, const uint8_t *expected)
{
    uint8_t actual[BIT_FLIP_FLASH_BYTES] = {0U};

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_read(device, 0U, actual, sizeof(actual)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, actual, sizeof(actual));
}

/* Byte 2 holds 0x0F. Bit 3 has value 0x08, and 0x0F with that bit inverted is 0x07. */
static void test_flip_inverts_only_the_chosen_bit_of_the_stored_byte(void)
{
    static const uint8_t expected[BIT_FLIP_FLASH_BYTES] = {
        0x5AU, 0xA5U, 0x07U, 0xF0U, 0x00U, 0xFFU, 0x3CU, 0xC3U,
        0x81U, 0x7EU, 0x12U, 0x34U, 0x56U, 0x78U, 0x9AU, 0xBCU,
    };

    create_source_device();
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        flash_image_flip_stored_bit(source_device, 2U, 3U, BIT_FLIP_IMAGE_PATH, &flipped_device));
    expect_flash(flipped_device, expected);
}

/* Byte 2 of the source device still holds 0x0F after the flip, so the source is unchanged. */
static void test_flip_leaves_the_source_device_unchanged(void)
{
    static const uint8_t expected[BIT_FLIP_FLASH_BYTES] = {
        0x5AU, 0xA5U, 0x0FU, 0xF0U, 0x00U, 0xFFU, 0x3CU, 0xC3U,
        0x81U, 0x7EU, 0x12U, 0x34U, 0x56U, 0x78U, 0x9AU, 0xBCU,
    };

    create_source_device();
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        flash_image_flip_stored_bit(source_device, 2U, 3U, BIT_FLIP_IMAGE_PATH, &flipped_device));
    expect_flash(source_device, expected);
}

/* The first byte 0x5A with bit 0 inverted is 0x5B. The last byte 0xBC with bit 7 inverted is 0x3C.
 * Bit 0 and bit 7 are the bit boundaries, and addresses 0 and 15 are the address boundaries. */
static void test_flip_changes_the_first_and_last_bit_of_the_flash(void)
{
    static const uint8_t first_flipped[BIT_FLIP_FLASH_BYTES] = {
        0x5BU, 0xA5U, 0x0FU, 0xF0U, 0x00U, 0xFFU, 0x3CU, 0xC3U,
        0x81U, 0x7EU, 0x12U, 0x34U, 0x56U, 0x78U, 0x9AU, 0xBCU,
    };
    static const uint8_t last_flipped[BIT_FLIP_FLASH_BYTES] = {
        0x5AU, 0xA5U, 0x0FU, 0xF0U, 0x00U, 0xFFU, 0x3CU, 0xC3U,
        0x81U, 0x7EU, 0x12U, 0x34U, 0x56U, 0x78U, 0x9AU, 0x3CU,
    };

    create_source_device();
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        flash_image_flip_stored_bit(source_device, 0U, 0U, BIT_FLIP_IMAGE_PATH, &flipped_device));
    expect_flash(flipped_device, first_flipped);
    fsim_device_destroy(flipped_device);
    flipped_device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          flash_image_flip_stored_bit(source_device, BIT_FLIP_FLASH_BYTES - 1U, 7U,
                                                      BIT_FLIP_IMAGE_PATH, &flipped_device));
    expect_flash(flipped_device, last_flipped);
}

/* The program is one operation and the erase of sector 1 is the second. Sector 1 is erased, so its
 * bytes read 0xFF and its erase count is 1; sector 0 has no erase. The operation count is read
 * before the bytes, because a read is an operation too. */
static void test_flip_keeps_the_erase_counts_and_the_operation_count(void)
{
    static const uint8_t expected[BIT_FLIP_FLASH_BYTES] = {
        0x5AU, 0xA5U, 0x07U, 0xF0U, 0x00U, 0xFFU, 0x3CU, 0xC3U,
        0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
    };
    struct fsim_stats stats = {0U, 0U};
    uint64_t erase_count = 0U;

    create_source_device();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_erase_sector(source_device, 1U));
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_OK,
        flash_image_flip_stored_bit(source_device, 2U, 3U, BIT_FLIP_IMAGE_PATH, &flipped_device));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_device_get_stats(flipped_device, &stats));
    TEST_ASSERT_EQUAL_UINT64(2U, stats.operation_count);
    expect_flash(flipped_device, expected);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(flipped_device, 0U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(0U, erase_count);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, fsim_get_erase_count(flipped_device, 1U, &erase_count));
    TEST_ASSERT_EQUAL_UINT64(1U, erase_count);
}

static void test_flip_rejects_an_address_at_the_end_of_the_flash(void)
{
    create_source_device();
    struct fsim_device *output = source_device;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OUT_OF_RANGE,
                          flash_image_flip_stored_bit(source_device, BIT_FLIP_FLASH_BYTES, 0U,
                                                      BIT_FLIP_IMAGE_PATH, &output));
    TEST_ASSERT_NULL(output);
}

static void test_flip_rejects_a_bit_index_of_eight(void)
{
    create_source_device();
    struct fsim_device *output = source_device;
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_INVALID_ARGUMENT,
        flash_image_flip_stored_bit(source_device, 0U, 8U, BIT_FLIP_IMAGE_PATH, &output));
    TEST_ASSERT_NULL(output);
}

static void test_flip_rejects_each_null_argument(void)
{
    create_source_device();
    struct fsim_device *output = source_device;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          flash_image_flip_stored_bit(NULL, 0U, 0U, BIT_FLIP_IMAGE_PATH, &output));
    TEST_ASSERT_NULL(output);
    output = source_device;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_ARGUMENT,
                          flash_image_flip_stored_bit(source_device, 0U, 0U, NULL, &output));
    TEST_ASSERT_NULL(output);
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_INVALID_ARGUMENT,
        flash_image_flip_stored_bit(source_device, 0U, 0U, BIT_FLIP_IMAGE_PATH, NULL));
}

/* The directory of the path does not exist, so the image cannot be written. */
static void test_flip_reports_io_error_when_the_image_cannot_be_written(void)
{
    create_source_device();
    struct fsim_device *output = source_device;
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_IO_ERROR,
                          flash_image_flip_stored_bit(source_device, 0U, 0U,
                                                      "flash-image-bit-flip-missing/image.bin",
                                                      &output));
    TEST_ASSERT_NULL(output);
}

/* The ESP32 board profile has a program page, which an image does not store, so the save refuses
 * it and the flip returns that refusal. */
static void test_flip_passes_on_the_refusal_of_a_profile_with_a_program_page(void)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_board_create_device(&fsim_board_esp32_spi_nor, &source_device));
    struct fsim_device *output = source_device;
    TEST_ASSERT_EQUAL_INT(
        FSIM_STATUS_UNSUPPORTED_PROFILE,
        flash_image_flip_stored_bit(source_device, 0U, 0U, BIT_FLIP_IMAGE_PATH, &output));
    TEST_ASSERT_NULL(output);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_flip_inverts_only_the_chosen_bit_of_the_stored_byte);
    RUN_TEST(test_flip_leaves_the_source_device_unchanged);
    RUN_TEST(test_flip_changes_the_first_and_last_bit_of_the_flash);
    RUN_TEST(test_flip_keeps_the_erase_counts_and_the_operation_count);
    RUN_TEST(test_flip_rejects_an_address_at_the_end_of_the_flash);
    RUN_TEST(test_flip_rejects_a_bit_index_of_eight);
    RUN_TEST(test_flip_rejects_each_null_argument);
    RUN_TEST(test_flip_reports_io_error_when_the_image_cannot_be_written);
    RUN_TEST(test_flip_passes_on_the_refusal_of_a_profile_with_a_program_page);
    return UNITY_END();
}
