#include "flash_image_bit_flip.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <flashsim/flashsim.h>

/* The layout of image format v2 (docs/flash-image-format.md): the header, the erase counters, the
 * weak-sector flags, the unstable-bit masks, the stored bytes and the CRC32C of the body. */
#define FLASH_IMAGE_HEADER_BYTES        48U
#define FLASH_IMAGE_TRAILER_BYTES       4U
#define FLASH_IMAGE_ERASE_COUNT_BYTES   8U
#define FLASH_IMAGE_WEAK_FLAG_BYTES     1U
#define FLASH_IMAGE_UNSTABLE_MASK_BYTES 1U
#define FLASH_IMAGE_BITS_PER_BYTE       8U
#define FLASH_IMAGE_CRC32C_POLYNOMIAL   0x82F63B78U
#define FLASH_IMAGE_CRC32C_ALL_ONES     0xFFFFFFFFU

/* Returns the CRC32C of length_bytes bytes at bytes: the reflected Castagnoli polynomial, with an
 * initial value and a final XOR of all ones. */
static uint32_t flash_image_crc32c(const uint8_t *bytes, size_t length_bytes)
{
    uint32_t crc = FLASH_IMAGE_CRC32C_ALL_ONES;

    for (size_t index = 0U; index < length_bytes; ++index) {
        crc ^= bytes[index];
        for (unsigned int bit = 0U; bit < FLASH_IMAGE_BITS_PER_BYTE; ++bit) {
            const uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (FLASH_IMAGE_CRC32C_POLYNOMIAL & mask);
        }
    }
    return crc ^ FLASH_IMAGE_CRC32C_ALL_ONES;
}

/* Stores value at destination in little-endian order. */
static void flash_image_store_u32_le(uint8_t *destination, uint32_t value)
{
    for (size_t index = 0U; index < sizeof(uint32_t); ++index) {
        destination[index] = (uint8_t)(value >> (index * FLASH_IMAGE_BITS_PER_BYTE));
    }
}

/* Returns the offset of the first stored flash byte in an image of a device with sector_count
 * sectors and flash_bytes bytes of flash. */
static size_t flash_image_storage_offset(size_t sector_count, size_t flash_bytes)
{
    return FLASH_IMAGE_HEADER_BYTES +
           (sector_count * (FLASH_IMAGE_ERASE_COUNT_BYTES + FLASH_IMAGE_WEAK_FLAG_BYTES)) +
           (flash_bytes * FLASH_IMAGE_UNSTABLE_MASK_BYTES);
}

/* Reads exactly size_bytes of the file at path into bytes. Returns false when the file cannot be
 * opened, read in full, or closed. */
static bool flash_image_read_file(const char *path, uint8_t *bytes, size_t size_bytes)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }

    const bool read_in_full = fread(bytes, 1U, size_bytes, file) == size_bytes;
    return fclose(file) == 0 && read_in_full;
}

/* Writes size_bytes of bytes to the file at path, replacing it. Returns false when the file cannot
 * be opened, written in full, or closed. */
static bool flash_image_write_file(const char *path, const uint8_t *bytes, size_t size_bytes)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return false;
    }

    const bool written_in_full = fwrite(bytes, 1U, size_bytes, file) == size_bytes;
    return fclose(file) == 0 && written_in_full;
}

/* Inverts bit_index of the stored flash byte at address_bytes in an image buffer, and recomputes
 * the CRC32C of the body so that the image still loads. */
static void flash_image_invert_stored_bit(uint8_t *image, size_t image_bytes,
                                          size_t storage_offset_bytes, size_t address_bytes,
                                          unsigned int bit_index)
{
    const size_t body_bytes = image_bytes - FLASH_IMAGE_HEADER_BYTES - FLASH_IMAGE_TRAILER_BYTES;

    image[storage_offset_bytes + address_bytes] ^= (uint8_t)(1U << bit_index);
    flash_image_store_u32_le(&image[image_bytes - FLASH_IMAGE_TRAILER_BYTES],
                             flash_image_crc32c(&image[FLASH_IMAGE_HEADER_BYTES], body_bytes));
}

enum fsim_status flash_image_flip_stored_bit(const struct fsim_device *device, size_t address_bytes,
                                             unsigned int bit_index, const char *scratch_path,
                                             struct fsim_device **device_out)
{
    if (device_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    *device_out = NULL;
    if (device == NULL || scratch_path == NULL || bit_index >= FLASH_IMAGE_BITS_PER_BYTE) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    struct fsim_geometry geometry = {0U, 0U, 0U, 0U};
    enum fsim_status status = fsim_device_get_geometry(device, &geometry);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    const size_t flash_bytes = geometry.sector_size_bytes * geometry.sector_count;
    if (address_bytes >= flash_bytes) {
        return FSIM_STATUS_OUT_OF_RANGE;
    }

    const size_t storage_offset_bytes =
        flash_image_storage_offset(geometry.sector_count, flash_bytes);
    const size_t image_bytes = storage_offset_bytes + flash_bytes + FLASH_IMAGE_TRAILER_BYTES;
    uint8_t *image = malloc(image_bytes);
    if (image == NULL) {
        return FSIM_STATUS_NO_MEMORY;
    }

    status = fsim_device_save_image(device, scratch_path);
    if (status == FSIM_STATUS_OK && !flash_image_read_file(scratch_path, image, image_bytes)) {
        status = FSIM_STATUS_IO_ERROR;
    }
    if (status == FSIM_STATUS_OK) {
        flash_image_invert_stored_bit(image, image_bytes, storage_offset_bytes, address_bytes,
                                      bit_index);
        status = flash_image_write_file(scratch_path, image, image_bytes) ? FSIM_STATUS_OK
                                                                          : FSIM_STATUS_IO_ERROR;
    }
    if (status == FSIM_STATUS_OK) {
        status = fsim_device_load_image(scratch_path, device_out);
    }
    free(image);
    return status;
}
