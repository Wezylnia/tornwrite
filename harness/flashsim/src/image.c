#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

/* Image format v2 (docs/flash-image-format.md): a 48-byte header, the body, and a CRC32C trailer.
 */
#define FSIM_IMAGE_HEADER_SIZE    48U
#define FSIM_IMAGE_TRAILER_SIZE   4U
#define FSIM_IMAGE_FORMAT_VERSION 2U

#define FSIM_IMAGE_PROFILE_GENERIC_NOR 1U

/* Byte offsets of the header fields. */
enum {
    FSIM_IMAGE_VERSION_OFFSET = 4,
    FSIM_IMAGE_HEADER_SIZE_OFFSET = 6,
    FSIM_IMAGE_SECTOR_SIZE_OFFSET = 8,
    FSIM_IMAGE_SECTOR_COUNT_OFFSET = 12,
    FSIM_IMAGE_READ_UNIT_OFFSET = 16,
    FSIM_IMAGE_PROGRAM_UNIT_OFFSET = 20,
    FSIM_IMAGE_PROFILE_OFFSET = 24,
    FSIM_IMAGE_OPERATION_COUNT_OFFSET = 28,
    FSIM_IMAGE_DATA_SIZE_OFFSET = 36,
    FSIM_IMAGE_HEADER_CRC_OFFSET = 44
};

/* CRC32C: the reflected Castagnoli polynomial. */
#define FSIM_CRC32C_POLYNOMIAL 0x82F63B78U

static const uint8_t fsim_image_magic[4] = {0x46U, 0x53U, 0x44U, 0x49U};

static void fsim_store_u16_le(uint8_t *destination, uint16_t value)
{
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> FSIM_BITS_PER_BYTE);
}

static void fsim_store_u32_le(uint8_t *destination, uint32_t value)
{
    for (size_t index = 0U; index < sizeof(uint32_t); ++index) {
        destination[index] = (uint8_t)(value >> (index * FSIM_BITS_PER_BYTE));
    }
}

static void fsim_store_u64_le(uint8_t *destination, uint64_t value)
{
    for (size_t index = 0U; index < sizeof(uint64_t); ++index) {
        destination[index] = (uint8_t)(value >> (index * FSIM_BITS_PER_BYTE));
    }
}

static uint16_t fsim_load_u16_le(const uint8_t *source)
{
    return (uint16_t)((uint16_t)source[0] | (uint16_t)((uint16_t)source[1] << FSIM_BITS_PER_BYTE));
}

static uint32_t fsim_load_u32_le(const uint8_t *source)
{
    uint32_t value = 0U;
    for (size_t index = 0U; index < sizeof(uint32_t); ++index) {
        value |= (uint32_t)source[index] << (index * FSIM_BITS_PER_BYTE);
    }
    return value;
}

static uint64_t fsim_load_u64_le(const uint8_t *source)
{
    uint64_t value = 0U;
    for (size_t index = 0U; index < sizeof(uint64_t); ++index) {
        value |= (uint64_t)source[index] << (index * FSIM_BITS_PER_BYTE);
    }
    return value;
}

static uint32_t fsim_crc32c(const uint8_t *bytes, size_t length_bytes)
{
    uint32_t crc = UINT32_MAX;
    for (size_t index = 0U; index < length_bytes; ++index) {
        crc ^= bytes[index];
        for (unsigned int bit = 0U; bit < FSIM_BITS_PER_BYTE; ++bit) {
            const uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (FSIM_CRC32C_POLYNOMIAL & mask);
        }
    }
    return crc ^ UINT32_MAX;
}

/* The body holds an erase counter and a weak-sector flag per sector, then the unstable-bit masks
 * and the flash bytes, each data_size_bytes long. */
static FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_calculate_image_size(size_t sector_count, size_t data_size_bytes, size_t *image_size_out)
{
    size_t image_size = FSIM_IMAGE_HEADER_SIZE + FSIM_IMAGE_TRAILER_SIZE;
    if (sector_count > (SIZE_MAX - image_size) / sizeof(uint64_t)) {
        return FSIM_STATUS_COUNTER_OVERFLOW;
    }

    image_size += sector_count * sizeof(uint64_t);
    if (sector_count > SIZE_MAX - image_size ||
        data_size_bytes > (SIZE_MAX - image_size - sector_count) / 2U) {
        return FSIM_STATUS_COUNTER_OVERFLOW;
    }
    image_size += sector_count + data_size_bytes * 2U;
    *image_size_out = image_size;
    return FSIM_STATUS_OK;
}

static void fsim_write_image_header(uint8_t *image, const struct fsim_device *device,
                                    uint64_t data_size_u64)
{
    memcpy(image, fsim_image_magic, sizeof(fsim_image_magic));
    fsim_store_u16_le(&image[FSIM_IMAGE_VERSION_OFFSET], FSIM_IMAGE_FORMAT_VERSION);
    fsim_store_u16_le(&image[FSIM_IMAGE_HEADER_SIZE_OFFSET], FSIM_IMAGE_HEADER_SIZE);
    fsim_store_u32_le(&image[FSIM_IMAGE_SECTOR_SIZE_OFFSET],
                      (uint32_t)device->geometry.sector_size_bytes);
    fsim_store_u32_le(&image[FSIM_IMAGE_SECTOR_COUNT_OFFSET],
                      (uint32_t)device->geometry.sector_count);
    fsim_store_u32_le(&image[FSIM_IMAGE_READ_UNIT_OFFSET],
                      (uint32_t)device->geometry.read_unit_bytes);
    fsim_store_u32_le(&image[FSIM_IMAGE_PROGRAM_UNIT_OFFSET],
                      (uint32_t)device->geometry.program_unit_bytes);
    fsim_store_u32_le(&image[FSIM_IMAGE_PROFILE_OFFSET], FSIM_IMAGE_PROFILE_GENERIC_NOR);
    fsim_store_u64_le(&image[FSIM_IMAGE_OPERATION_COUNT_OFFSET], device->stats.operation_count);
    fsim_store_u64_le(&image[FSIM_IMAGE_DATA_SIZE_OFFSET], data_size_u64);
    fsim_store_u32_le(&image[FSIM_IMAGE_HEADER_CRC_OFFSET],
                      fsim_crc32c(image, FSIM_IMAGE_HEADER_CRC_OFFSET));
}

static void fsim_write_image_body(uint8_t *image, const struct fsim_device *device,
                                  size_t image_size)
{
    size_t body_offset = FSIM_IMAGE_HEADER_SIZE;
    for (size_t sector = 0U; sector < device->geometry.sector_count; ++sector) {
        fsim_store_u64_le(&image[body_offset], device->erase_counts[sector]);
        body_offset += sizeof(uint64_t);
    }
    memcpy(&image[body_offset], device->weak_sectors, device->geometry.sector_count);
    body_offset += device->geometry.sector_count;
    memcpy(&image[body_offset], device->unstable_masks, device->size_bytes);
    body_offset += device->size_bytes;
    memcpy(&image[body_offset], device->storage, device->size_bytes);
    const size_t body_size = image_size - FSIM_IMAGE_HEADER_SIZE - FSIM_IMAGE_TRAILER_SIZE;
    fsim_store_u32_le(&image[image_size - FSIM_IMAGE_TRAILER_SIZE],
                      fsim_crc32c(&image[FSIM_IMAGE_HEADER_SIZE], body_size));
}

/* Returns true when an image can hold the profile: the generic NOR bit rules, with no program page,
 * no endurance, no pre-program erase and no program that settles unstable bits, which the image
 * does not store. */
static bool fsim_profile_is_storable(const struct fsim_profile *profile)
{
    return fsim_profile_is_generic_nor(profile) && profile->program_page_bytes == 0U &&
           profile->endurance_erases == 0U && !profile->erase_starts_with_pre_program &&
           !profile->program_settles_unstable_bits;
}

static FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_encode_image(const struct fsim_device *device, uint8_t **image_out, size_t *image_size_out)
{
    if (image_out == NULL || image_size_out == NULL || device == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    *image_out = NULL;
    *image_size_out = 0U;
    if (!fsim_profile_is_storable(&device->profile)) {
        return FSIM_STATUS_UNSUPPORTED_PROFILE;
    }

    if (device->geometry.sector_size_bytes > UINT32_MAX ||
        device->geometry.sector_count > UINT32_MAX ||
        device->geometry.read_unit_bytes > UINT32_MAX ||
        device->geometry.program_unit_bytes > UINT32_MAX) {
        return FSIM_STATUS_INVALID_GEOMETRY;
    }

    const uint64_t data_size_u64 = (uint64_t)device->size_bytes;
    if ((size_t)data_size_u64 != device->size_bytes) {
        return FSIM_STATUS_COUNTER_OVERFLOW;
    }

    size_t image_size = 0U;
    const enum fsim_status size_status =
        fsim_calculate_image_size(device->geometry.sector_count, device->size_bytes, &image_size);
    if (size_status != FSIM_STATUS_OK) {
        return size_status;
    }

    uint8_t *image = malloc(image_size);
    if (image == NULL) {
        return FSIM_STATUS_NO_MEMORY;
    }

    fsim_write_image_header(image, device, data_size_u64);

    fsim_write_image_body(image, device, image_size);

    *image_out = image;
    *image_size_out = image_size;
    return FSIM_STATUS_OK;
}

static FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_validate_image_header(const uint8_t *image,
                                                                           size_t image_size)
{
    if (image_size < FSIM_IMAGE_HEADER_SIZE + FSIM_IMAGE_TRAILER_SIZE ||
        memcmp(image, fsim_image_magic, sizeof(fsim_image_magic)) != 0 ||
        fsim_load_u16_le(&image[FSIM_IMAGE_VERSION_OFFSET]) != FSIM_IMAGE_FORMAT_VERSION ||
        fsim_load_u16_le(&image[FSIM_IMAGE_HEADER_SIZE_OFFSET]) != FSIM_IMAGE_HEADER_SIZE ||
        fsim_load_u32_le(&image[FSIM_IMAGE_HEADER_CRC_OFFSET]) !=
            fsim_crc32c(image, FSIM_IMAGE_HEADER_CRC_OFFSET)) {
        return FSIM_STATUS_INVALID_IMAGE;
    }
    return FSIM_STATUS_OK;
}

static bool fsim_image_body_checksum_is_valid(const uint8_t *image, size_t image_size)
{
    const size_t body_size = image_size - FSIM_IMAGE_HEADER_SIZE - FSIM_IMAGE_TRAILER_SIZE;
    return fsim_load_u32_le(&image[image_size - FSIM_IMAGE_TRAILER_SIZE]) ==
           fsim_crc32c(&image[FSIM_IMAGE_HEADER_SIZE], body_size);
}

static FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_decode_image_geometry(const uint8_t *image, size_t image_size,
                           struct fsim_geometry *geometry_out)
{
    const uint32_t sector_size = fsim_load_u32_le(&image[FSIM_IMAGE_SECTOR_SIZE_OFFSET]);
    const uint32_t sector_count = fsim_load_u32_le(&image[FSIM_IMAGE_SECTOR_COUNT_OFFSET]);
    const uint32_t read_unit = fsim_load_u32_le(&image[FSIM_IMAGE_READ_UNIT_OFFSET]);
    const uint32_t program_unit = fsim_load_u32_le(&image[FSIM_IMAGE_PROGRAM_UNIT_OFFSET]);
    const uint64_t data_size = fsim_load_u64_le(&image[FSIM_IMAGE_DATA_SIZE_OFFSET]);
    if (data_size != (uint64_t)sector_size * sector_count) {
        return FSIM_STATUS_INVALID_IMAGE;
    }
#if SIZE_MAX < UINT64_MAX
    if (data_size > (uint64_t)SIZE_MAX) {
        return FSIM_STATUS_INVALID_IMAGE;
    }
#endif
#if SIZE_MAX < UINT32_MAX
    if (sector_size > SIZE_MAX || sector_count > SIZE_MAX || read_unit > SIZE_MAX ||
        program_unit > SIZE_MAX) {
        return FSIM_STATUS_INVALID_IMAGE;
    }
#endif

    size_t expected_image_size = 0U;
    if (fsim_calculate_image_size((size_t)sector_count, (size_t)data_size, &expected_image_size) !=
            FSIM_STATUS_OK ||
        expected_image_size != image_size) {
        return FSIM_STATUS_INVALID_IMAGE;
    }
    *geometry_out = (struct fsim_geometry){(size_t)sector_size, (size_t)sector_count,
                                           (size_t)read_unit, (size_t)program_unit};
    return FSIM_STATUS_OK;
}

static bool fsim_image_weak_sector_flags_are_valid(const uint8_t *image,
                                                   const struct fsim_geometry *geometry)
{
    const size_t flags_offset =
        FSIM_IMAGE_HEADER_SIZE + (geometry->sector_count * sizeof(uint64_t));
    for (size_t sector = 0U; sector < geometry->sector_count; ++sector) {
        if (image[flags_offset + sector] > FSIM_WEAK_SECTOR_FLAG) {
            return false;
        }
    }
    return true;
}

static FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_validate_image(const uint8_t *image, size_t image_size, struct fsim_geometry *geometry_out)
{
    const enum fsim_status header_status = fsim_validate_image_header(image, image_size);
    if (header_status != FSIM_STATUS_OK) {
        return header_status;
    }
    if (fsim_load_u32_le(&image[FSIM_IMAGE_PROFILE_OFFSET]) != FSIM_IMAGE_PROFILE_GENERIC_NOR) {
        return FSIM_STATUS_UNSUPPORTED_PROFILE;
    }

    const enum fsim_status geometry_status =
        fsim_decode_image_geometry(image, image_size, geometry_out);
    if (geometry_status != FSIM_STATUS_OK) {
        return geometry_status;
    }
    if (!fsim_image_weak_sector_flags_are_valid(image, geometry_out) ||
        !fsim_image_body_checksum_is_valid(image, image_size)) {
        return FSIM_STATUS_INVALID_IMAGE;
    }
    return FSIM_STATUS_OK;
}

static FSIM_WARN_UNUSED_RESULT enum fsim_status
fsim_decode_image(const uint8_t *image, size_t image_size, struct fsim_device **device_out)
{
    if (image == NULL || device_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    *device_out = NULL;
    struct fsim_geometry geometry = {0U, 0U, 0U, 0U};
    const enum fsim_status validation_status = fsim_validate_image(image, image_size, &geometry);
    if (validation_status != FSIM_STATUS_OK) {
        return validation_status;
    }

    struct fsim_device *device = NULL;
    const enum fsim_status create_status =
        fsim_device_create(&geometry, &fsim_profile_generic_nor, &device);
    if (create_status != FSIM_STATUS_OK) {
        return create_status == FSIM_STATUS_NO_MEMORY ? create_status : FSIM_STATUS_INVALID_IMAGE;
    }

    device->stats.operation_count = fsim_load_u64_le(&image[FSIM_IMAGE_OPERATION_COUNT_OFFSET]);
    size_t body_offset = FSIM_IMAGE_HEADER_SIZE;
    for (size_t sector = 0U; sector < geometry.sector_count; ++sector) {
        device->erase_counts[sector] = fsim_load_u64_le(&image[body_offset]);
        body_offset += sizeof(uint64_t);
    }
    memcpy(device->weak_sectors, &image[body_offset], geometry.sector_count);
    body_offset += geometry.sector_count;
    memcpy(device->unstable_masks, &image[body_offset], device->size_bytes);
    body_offset += device->size_bytes;
    memcpy(device->storage, &image[body_offset], device->size_bytes);
    *device_out = device;
    return FSIM_STATUS_OK;
}

enum fsim_status fsim_device_save_image(const struct fsim_device *device, const char *path)
{
    if (device == NULL || path == NULL || device->resolve_at_first_access) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    uint8_t *image = NULL;
    size_t image_size = 0U;
    const enum fsim_status encode_status = fsim_encode_image(device, &image, &image_size);
    if (encode_status != FSIM_STATUS_OK) {
        return encode_status;
    }

    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        free(image);
        return FSIM_STATUS_IO_ERROR;
    }

    const size_t written = fwrite(image, 1U, image_size, file);
    const int close_status = fclose(file);
    free(image);
    if (written != image_size || close_status != 0) {
        return FSIM_STATUS_IO_ERROR;
    }
    return FSIM_STATUS_OK;
}

/* Closes the file that a load was reading when the load failed. The load's own error is returned,
 * unless closing the file fails too, in which case the close failure is reported. */
static enum fsim_status fsim_close_after_failed_load(FILE *file, enum fsim_status load_status)
{
    if (fclose(file) != 0) {
        return FSIM_STATUS_IO_ERROR;
    }
    return load_status;
}

enum fsim_status fsim_device_load_image(const char *path, struct fsim_device **device_out)
{
    if (path == NULL || device_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    *device_out = NULL;
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return FSIM_STATUS_IO_ERROR;
    }

    if (fseek(file, 0L, SEEK_END) != 0) {
        return fsim_close_after_failed_load(file, FSIM_STATUS_IO_ERROR);
    }
    const long file_size_long = ftell(file);
    if (file_size_long < 0L || (uintmax_t)file_size_long > (uintmax_t)SIZE_MAX) {
        return fsim_close_after_failed_load(file, FSIM_STATUS_IO_ERROR);
    }

    const size_t file_size = (size_t)file_size_long;
    if (file_size < FSIM_IMAGE_HEADER_SIZE + FSIM_IMAGE_TRAILER_SIZE) {
        return fsim_close_after_failed_load(file, FSIM_STATUS_INVALID_IMAGE);
    }

    uint8_t *image = malloc(file_size);
    if (image == NULL) {
        return fsim_close_after_failed_load(file, FSIM_STATUS_NO_MEMORY);
    }

    if (fseek(file, 0L, SEEK_SET) != 0 || fread(image, 1U, file_size, file) != file_size) {
        free(image);
        return fsim_close_after_failed_load(file, FSIM_STATUS_IO_ERROR);
    }
    if (fclose(file) != 0) {
        free(image);
        return FSIM_STATUS_IO_ERROR;
    }

    const enum fsim_status decode_status = fsim_decode_image(image, file_size, device_out);
    free(image);
    return decode_status;
}
