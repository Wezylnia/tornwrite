#ifndef FLASH_IMAGE_BIT_FLIP_H
#define FLASH_IMAGE_BIT_FLIP_H

#include <stddef.h>

#include <flashsim/flashsim.h>

/* A test tool, not a fault model. A program operation can only clear a stored bit, and an erase
 * sets whole sectors, so this tool is the way to make a stored 0 bit read as 1 or a 1 bit read as
 * 0 at a chosen address. It saves the image of a device, inverts one bit of the flash bytes in the
 * image, recomputes the CRC32C of the image body, and loads the result as a new device. */

/* Returns through `device_out` a new device whose flash bytes are those of `device` with bit
 * `bit_index` of the byte at `address_bytes` inverted; bit 0 is the least significant bit. The
 * erase counts and the operation count are kept as saved, and the image body is otherwise
 * unchanged. `device` is not changed. The image is written to `scratch_path`, and the file stays
 * there after the call. The caller owns the returned device and destroys it with
 * fsim_device_destroy. On failure `device_out` is NULL. Returns INVALID_ARGUMENT for a NULL
 * argument or a `bit_index` of 8 or more, OUT_OF_RANGE for an `address_bytes` at or past the end of
 * the flash, IO_ERROR when the image file cannot be written or read back, NO_MEMORY when the image
 * buffer cannot be allocated, and otherwise the status of fsim_device_save_image or
 * fsim_device_load_image, such as UNSUPPORTED_PROFILE for a board profile with a program page. */
FSIM_WARN_UNUSED_RESULT enum fsim_status
flash_image_flip_stored_bit(const struct fsim_device *device, size_t address_bytes,
                            unsigned int bit_index, const char *scratch_path,
                            struct fsim_device **device_out);

#endif
