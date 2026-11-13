#include <errno.h>
#include <stdbool.h>
#include <stdio.h>

#include <flashsim/flashsim.h>

#include "unity.h"

static const char image_path[] = "flashsim-image-test.bin";
static const uint8_t expected_flash_data[8] = {0xFFU, 0xFFU, 0xFFU, 0xFFU,
                                               0x12U, 0x34U, 0x56U, 0x78U};
static const uint8_t expected_image_header[48] = {
    0x46U, 0x53U, 0x44U, 0x49U, 0x02U, 0x00U, 0x30U, 0x00U, 0x04U, 0x00U, 0x00U, 0x00U,
    0x02U, 0x00U, 0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U,
    0x01U, 0x00U, 0x00U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x08U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x41U, 0xC5U, 0x0AU, 0x41U,
};
static const uint8_t expected_body_crc[4] = {0x5EU, 0xA5U, 0x7EU, 0xDFU};
static const uint8_t unknown_profile_header_tail[4] = {0x86U, 0xDDU, 0xCEU, 0x18U};

static enum fsim_status create_test_image(void);

/* Removes the image file when it exists; any other failure fails the test. */
static void remove_image_file(void)
{
    if (remove(image_path) != 0 && errno != ENOENT) {
        TEST_FAIL_MESSAGE("could not remove the test image file");
    }
}

/* Writes a well-formed image of format version 1: a valid header CRC and body CRC, with no
 * weak-sector flags or unstable-bit masks in its body. */
static bool write_version_one_image(void)
{
    static const uint8_t header[48] = {
        0x46U, 0x53U, 0x44U, 0x49U, 0x01U, 0x00U, 0x30U, 0x00U, 0x04U, 0x00U, 0x00U, 0x00U,
        0x02U, 0x00U, 0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U,
        0x01U, 0x00U, 0x00U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
        0x08U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0xCDU, 0x8CU, 0xA6U, 0x22U,
    };
    static const uint8_t body[28] = {
        0x01U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
        0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
        0x12U, 0x34U, 0x56U, 0x78U, 0x58U, 0xB9U, 0x04U, 0x46U,
    };
    FILE *file = fopen(image_path, "wb");
    if (file == NULL) {
        return false;
    }

    const bool wrote_image = fwrite(header, 1U, sizeof(header), file) == sizeof(header) &&
                             fwrite(body, 1U, sizeof(body), file) == sizeof(body);
    return fclose(file) == 0 && wrote_image;
}

void setUp(void)
{
}

void tearDown(void)
{
}

static bool read_image_header(const char *path, uint8_t *header, size_t header_size,
                              long *file_size_out)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }

    bool read_successfully = false;
    if (fseek(file, 0L, SEEK_END) == 0) {
        const long file_size = ftell(file);
        if (file_size >= 0L && fseek(file, 0L, SEEK_SET) == 0 &&
            fread(header, 1U, header_size, file) == header_size) {
            *file_size_out = file_size;
            read_successfully = true;
        }
    }

    if (fclose(file) != 0) {
        read_successfully = false;
    }
    return read_successfully;
}

static bool read_image_footer(const char *path, uint8_t footer[4])
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }

    bool read_successfully =
        fseek(file, -(long)sizeof(expected_body_crc), SEEK_END) == 0 &&
        fread(footer, 1U, sizeof(expected_body_crc), file) == sizeof(expected_body_crc);
    if (fclose(file) != 0) {
        read_successfully = false;
    }
    return read_successfully;
}

static bool write_bytes_at(const char *path, long offset, const uint8_t *bytes, size_t length_bytes)
{
    FILE *file = fopen(path, "r+b");
    if (file == NULL) {
        return false;
    }

    const bool write_successfully =
        fseek(file, offset, SEEK_SET) == 0 && fwrite(bytes, 1U, length_bytes, file) == length_bytes;
    return fclose(file) == 0 && write_successfully;
}

static uint32_t test_crc32c(const uint8_t *bytes, size_t length_bytes)
{
    uint32_t crc = UINT32_MAX;
    for (size_t index = 0U; index < length_bytes; ++index) {
        crc ^= bytes[index];
        for (unsigned int bit = 0U; bit < 8U; ++bit) {
            const uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0x82F63B78U & mask);
        }
    }
    return crc ^ UINT32_MAX;
}

static bool read_whole_image(const char *path, uint8_t *image, size_t image_size)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }
    const bool read_succeeded = fread(image, 1U, image_size, file) == image_size;
    return fclose(file) == 0 && read_succeeded;
}

static bool write_whole_image(const char *path, const uint8_t *image, size_t image_size)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return false;
    }
    const bool write_succeeded = fwrite(image, 1U, image_size, file) == image_size;
    return fclose(file) == 0 && write_succeeded;
}

static void test_invalid_weak_sector_flag_is_rejected_with_valid_crc(void)
{
    uint8_t image[86] = {0U};
    struct fsim_device *loaded_device = NULL;

    remove_image_file();
    const enum fsim_status prepare_status = create_test_image();
    const bool read_succeeded = read_whole_image(image_path, image, sizeof(image));
    image[64U] = 2U;
    const uint32_t body_crc = test_crc32c(&image[48U], 34U);
    for (size_t index = 0U; index < sizeof(body_crc); ++index) {
        image[82U + index] = (uint8_t)(body_crc >> (index * 8U));
    }
    const bool write_succeeded = write_whole_image(image_path, image, sizeof(image));
    const enum fsim_status load_status = fsim_device_load_image(image_path, &loaded_device);
    const int load_left_device_null = loaded_device == NULL;
    fsim_device_destroy(loaded_device);
    remove_image_file();

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, prepare_status);
    TEST_ASSERT_TRUE(read_succeeded);
    TEST_ASSERT_TRUE(write_succeeded);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_IMAGE, load_status);
    TEST_ASSERT_TRUE(load_left_device_null);
}

static void test_custom_profile_cannot_be_saved_as_generic_image(void)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = 4U,
        .sector_count = 1U,
        .read_unit_bytes = 1U,
        .program_unit_bytes = 1U,
    };
    struct fsim_profile custom_profile = fsim_profile_generic_nor;
    struct fsim_device *device = NULL;

    remove_image_file();
    custom_profile.context = &custom_profile;
    const enum fsim_status create_status = fsim_device_create(&geometry, &custom_profile, &device);
    const enum fsim_status save_status = fsim_device_save_image(device, image_path);
    FILE *file = fopen(image_path, "rb");
    const int image_was_not_created = file == NULL;
    if (file != NULL) {
        TEST_ASSERT_EQUAL_INT(0, fclose(file));
    }
    fsim_device_destroy(device);
    remove_image_file();

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_UNSUPPORTED_PROFILE, save_status);
    TEST_ASSERT_TRUE(image_was_not_created);
}

/* The image does not hold the switch of a program that settles unstable bits, so a loaded device
 * would not settle. The save refuses the profile and writes no file. */
static void test_profile_that_settles_unstable_bits_cannot_be_saved_as_generic_image(void)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = 4U,
        .sector_count = 1U,
        .read_unit_bytes = 1U,
        .program_unit_bytes = 1U,
    };
    struct fsim_profile settling_profile = fsim_profile_generic_nor;
    struct fsim_device *device = NULL;

    remove_image_file();
    settling_profile.program_settles_unstable_bits = true;
    const enum fsim_status create_status =
        fsim_device_create(&geometry, &settling_profile, &device);
    const enum fsim_status save_status = fsim_device_save_image(device, image_path);
    FILE *file = fopen(image_path, "rb");
    const int image_was_not_created = file == NULL;
    if (file != NULL) {
        TEST_ASSERT_EQUAL_INT(0, fclose(file));
    }
    fsim_device_destroy(device);
    remove_image_file();

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_UNSUPPORTED_PROFILE, save_status);
    TEST_ASSERT_TRUE(image_was_not_created);
}

static void test_unknown_profile_id_is_reported_as_unsupported(void)
{
    struct fsim_device *loaded_device = NULL;
    const uint8_t unknown_profile_id[4] = {0x02U, 0x00U, 0x00U, 0x00U};
    bool header_was_updated = false;
    bool checksum_was_updated = false;

    const enum fsim_status prepare_status = create_test_image();
    if (prepare_status == FSIM_STATUS_OK) {
        header_was_updated =
            write_bytes_at(image_path, 24L, unknown_profile_id, sizeof(unknown_profile_id));
        checksum_was_updated = write_bytes_at(image_path, 44L, unknown_profile_header_tail,
                                              sizeof(unknown_profile_header_tail));
    }
    const enum fsim_status load_status = fsim_device_load_image(image_path, &loaded_device);
    const int load_left_device_null = loaded_device == NULL;
    fsim_device_destroy(loaded_device);
    remove_image_file();

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, prepare_status);
    TEST_ASSERT_TRUE(header_was_updated);
    TEST_ASSERT_TRUE(checksum_was_updated);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_UNSUPPORTED_PROFILE, load_status);
    TEST_ASSERT_TRUE(load_left_device_null);
}

static enum fsim_status create_test_image(void)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = 4U,
        .sector_count = 2U,
        .read_unit_bytes = 1U,
        .program_unit_bytes = 1U,
    };
    const struct fsim_timing timing = {1U, 2U, 3U};
    const uint8_t program_data[4] = {0x12U, 0x34U, 0x56U, 0x78U};
    struct fsim_device *device = NULL;

    remove_image_file();
    const enum fsim_status create_status =
        fsim_device_create(&geometry, &fsim_profile_generic_nor, &device);
    if (create_status != FSIM_STATUS_OK) {
        fsim_device_destroy(device);
        return create_status;
    }

    enum fsim_status status = fsim_device_set_timing(device, &timing);
    if (status == FSIM_STATUS_OK) {
        status = fsim_program(device, 4U, program_data, sizeof(program_data));
    }
    if (status == FSIM_STATUS_OK) {
        status = fsim_erase_sector(device, 0U);
    }
    if (status == FSIM_STATUS_OK) {
        status = fsim_device_save_image(device, image_path);
    }
    fsim_device_destroy(device);
    return status;
}

static void test_image_roundtrip_preserves_bytes_and_stable_counters(void)
{
    uint8_t header[sizeof(expected_image_header)] = {0U};
    uint8_t footer[sizeof(expected_body_crc)] = {0U};
    uint8_t actual_data[sizeof(expected_flash_data)] = {0U};
    uint64_t erase_count_zero = UINT64_MAX;
    uint64_t erase_count_one = UINT64_MAX;
    struct fsim_stats loaded_stats = {0U, 0U};
    struct fsim_device *loaded_device = NULL;
    long image_file_size = -1L;

    const enum fsim_status prepare_status = create_test_image();
    const bool header_read =
        read_image_header(image_path, header, sizeof(header), &image_file_size);
    const bool footer_read = read_image_footer(image_path, footer);
    const enum fsim_status load_status = fsim_device_load_image(image_path, &loaded_device);
    const enum fsim_status stats_status = fsim_device_get_stats(loaded_device, &loaded_stats);
    const enum fsim_status count_zero_status =
        fsim_get_erase_count(loaded_device, 0U, &erase_count_zero);
    const enum fsim_status count_one_status =
        fsim_get_erase_count(loaded_device, 1U, &erase_count_one);
    const enum fsim_status read_status =
        fsim_read(loaded_device, 0U, actual_data, sizeof(actual_data));
    fsim_device_destroy(loaded_device);
    remove_image_file();

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, prepare_status);
    TEST_ASSERT_TRUE(header_read);
    TEST_ASSERT_EQUAL_INT64(86L, image_file_size);
    TEST_ASSERT_TRUE(footer_read);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_image_header, header, sizeof(expected_image_header));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_body_crc, footer, sizeof(expected_body_crc));
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, load_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, stats_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, count_zero_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, count_one_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, read_status);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_flash_data, actual_data, sizeof(expected_flash_data));
    TEST_ASSERT_EQUAL_UINT64(2U, loaded_stats.operation_count);
    TEST_ASSERT_EQUAL_UINT64(0U, loaded_stats.simulated_time_ns);
    TEST_ASSERT_EQUAL_UINT64(1U, erase_count_zero);
    TEST_ASSERT_EQUAL_UINT64(0U, erase_count_one);
}

/* The loader reads format version 2 only, so a well-formed version 1 image is an invalid image. */
static void test_image_of_format_version_one_is_rejected(void)
{
    struct fsim_device *loaded_device = NULL;

    remove_image_file();
    const bool write_status = write_version_one_image();
    const enum fsim_status load_status = fsim_device_load_image(image_path, &loaded_device);
    const bool load_left_device_null = loaded_device == NULL;
    fsim_device_destroy(loaded_device);
    remove_image_file();

    TEST_ASSERT_TRUE(write_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_IMAGE, load_status);
    TEST_ASSERT_TRUE(load_left_device_null);
}

static void test_image_crc_mismatch_is_rejected(void)
{
    const struct fsim_geometry geometry = {
        .sector_size_bytes = 4U,
        .sector_count = 1U,
        .read_unit_bytes = 1U,
        .program_unit_bytes = 1U,
    };
    struct fsim_device *device = NULL;
    struct fsim_device *loaded_device = NULL;
    int corruption_succeeded = 0;

    remove_image_file();
    const enum fsim_status create_status =
        fsim_device_create(&geometry, &fsim_profile_generic_nor, &device);
    if (create_status != FSIM_STATUS_OK) {
        fsim_device_destroy(device);
        TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, create_status);
        return;
    }

    const enum fsim_status save_status = fsim_device_save_image(device, image_path);
    FILE *file = fopen(image_path, "r+b");
    if (file != NULL && fseek(file, 56L, SEEK_SET) == 0) {
        const int byte = fgetc(file);
        if (byte != EOF && fseek(file, 56L, SEEK_SET) == 0 && fputc(byte ^ 0x01, file) != EOF) {
            corruption_succeeded = 1;
        }
    }
    const int close_status = file == NULL ? 0 : fclose(file);
    const enum fsim_status load_status = fsim_device_load_image(image_path, &loaded_device);
    const int load_left_device_null = loaded_device == NULL;
    fsim_device_destroy(loaded_device);
    fsim_device_destroy(device);
    remove_image_file();

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, save_status);
    TEST_ASSERT_TRUE(corruption_succeeded);
    TEST_ASSERT_EQUAL_INT(0, close_status);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_IMAGE, load_status);
    TEST_ASSERT_TRUE(load_left_device_null);
}

static void test_image_header_crc_mismatch_is_rejected(void)
{
    struct fsim_device *loaded_device = NULL;
    const uint8_t damaged_sector_size[1] = {0x08U};
    bool header_was_damaged = false;

    const enum fsim_status prepare_status = create_test_image();
    if (prepare_status == FSIM_STATUS_OK) {
        header_was_damaged =
            write_bytes_at(image_path, 8L, damaged_sector_size, sizeof(damaged_sector_size));
    }
    const enum fsim_status load_status = fsim_device_load_image(image_path, &loaded_device);
    const int load_left_device_null = loaded_device == NULL;
    fsim_device_destroy(loaded_device);
    remove_image_file();

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, prepare_status);
    TEST_ASSERT_TRUE(header_was_damaged);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_IMAGE, load_status);
    TEST_ASSERT_TRUE(load_left_device_null);
}

/* The test image is 48 + 8 * 2 + 2 + 2 * 8 + 4 = 86 bytes long. One byte less is rejected, and no
 * device is returned. */
static void test_truncated_image_is_rejected(void)
{
    uint8_t image[86] = {0U};
    struct fsim_device *loaded_device = NULL;

    const enum fsim_status prepare_status = create_test_image();
    const bool image_was_read =
        prepare_status == FSIM_STATUS_OK && read_whole_image(image_path, image, sizeof(image));
    const bool image_was_truncated =
        image_was_read && write_whole_image(image_path, image, sizeof(image) - 1U);
    const enum fsim_status load_status = fsim_device_load_image(image_path, &loaded_device);
    const bool load_left_device_null = loaded_device == NULL;
    fsim_device_destroy(loaded_device);
    remove_image_file();

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, prepare_status);
    TEST_ASSERT_TRUE(image_was_truncated);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_IMAGE, load_status);
    TEST_ASSERT_TRUE(load_left_device_null);
}

static void test_extended_image_is_rejected(void)
{
    struct fsim_device *loaded_device = NULL;
    int extra_byte_was_appended = 0;

    const enum fsim_status prepare_status = create_test_image();
    FILE *file = prepare_status == FSIM_STATUS_OK ? fopen(image_path, "ab") : NULL;
    if (file != NULL) {
        extra_byte_was_appended = fputc(0x00, file) != EOF;
        if (fclose(file) != 0) {
            extra_byte_was_appended = 0;
        }
    }
    const enum fsim_status load_status = fsim_device_load_image(image_path, &loaded_device);
    const int load_left_device_null = loaded_device == NULL;
    fsim_device_destroy(loaded_device);
    remove_image_file();

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK, prepare_status);
    TEST_ASSERT_TRUE(extra_byte_was_appended);
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_INVALID_IMAGE, load_status);
    TEST_ASSERT_TRUE(load_left_device_null);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_image_roundtrip_preserves_bytes_and_stable_counters);
    RUN_TEST(test_image_of_format_version_one_is_rejected);
    RUN_TEST(test_invalid_weak_sector_flag_is_rejected_with_valid_crc);
    RUN_TEST(test_image_crc_mismatch_is_rejected);
    RUN_TEST(test_image_header_crc_mismatch_is_rejected);
    RUN_TEST(test_truncated_image_is_rejected);
    RUN_TEST(test_extended_image_is_rejected);
    RUN_TEST(test_custom_profile_cannot_be_saved_as_generic_image);
    RUN_TEST(test_profile_that_settles_unstable_bits_cannot_be_saved_as_generic_image);
    RUN_TEST(test_unknown_profile_id_is_reported_as_unsupported);
    return UNITY_END();
}
