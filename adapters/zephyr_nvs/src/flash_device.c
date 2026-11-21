#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <zephyr_nvs_kv/flash_device.h>

#define ZEPHYR_NVS_FLASH_ERASED_VALUE    0xFFU
#define ZEPHYR_NVS_FLASH_READ_UNIT_BYTES 1U

enum zephyr_nvs_kv_status zephyr_nvs_flash_device_init(struct fsim_device *flash,
                                                       struct device *device_out)
{
    if (flash == NULL || device_out == NULL) {
        return ZEPHYR_NVS_KV_STATUS_INVALID_ARGUMENT;
    }
    struct fsim_geometry geometry = {0U, 0U, 0U, 0U};
    if (fsim_device_get_geometry(flash, &geometry) != FSIM_STATUS_OK ||
        geometry.read_unit_bytes != ZEPHYR_NVS_FLASH_READ_UNIT_BYTES) {
        return ZEPHYR_NVS_KV_STATUS_INVALID_ARGUMENT;
    }
    *device_out = (struct device){
        .flash = flash,
        .sector_size_bytes = geometry.sector_size_bytes,
        .sector_count = geometry.sector_count,
        .parameters = {.write_block_size = geometry.program_unit_bytes,
                       .erase_value = ZEPHYR_NVS_FLASH_ERASED_VALUE},
    };
    return ZEPHYR_NVS_KV_STATUS_OK;
}

/* Reports whether `length` bytes from `offset` lie on the device. The device size cannot overflow,
 * because flashsim created a device of that size. */
static bool flash_range_is_on_device(const struct device *dev, off_t offset, size_t length)
{
    if (dev == NULL || offset < 0) {
        return false;
    }
    const size_t device_bytes = dev->sector_size_bytes * dev->sector_count;
    const size_t start = (size_t)offset;
    return start <= device_bytes && length <= device_bytes - start;
}

/* Sets the first `len` bytes of `data` to zero. Does nothing for a NULL destination. */
static void flash_device_zero_fill(void *data, size_t len)
{
    if (data != NULL) {
        memset(data, 0, len);
    }
}

/* Reads through the device. A refused read or an offset outside the device leaves zeros in `data`.
 */
int flash_read(const struct device *dev, off_t offset, void *data, size_t len)
{
    if (!flash_range_is_on_device(dev, offset, len) || (data == NULL && len > 0U)) {
        flash_device_zero_fill(data, len);
        return -EINVAL;
    }
    if (fsim_read(dev->flash, (size_t)offset, data, len) == FSIM_STATUS_OK) {
        return 0;
    }
    flash_device_zero_fill(data, len);
    return -EIO;
}

int flash_write(const struct device *dev, off_t offset, const void *data, size_t len)
{
    if (!flash_range_is_on_device(dev, offset, len) || (data == NULL && len > 0U)) {
        return -EINVAL;
    }
    return fsim_program(dev->flash, (size_t)offset, data, len) == FSIM_STATUS_OK ? 0 : -EIO;
}

int flash_flatten(const struct device *dev, off_t offset, size_t size)
{
    if (!flash_range_is_on_device(dev, offset, size) ||
        (size_t)offset % dev->sector_size_bytes != 0U || size % dev->sector_size_bytes != 0U) {
        return -EINVAL;
    }
    const size_t first_sector = (size_t)offset / dev->sector_size_bytes;
    const size_t sector_end = first_sector + (size / dev->sector_size_bytes);
    for (size_t sector = first_sector; sector < sector_end; ++sector) {
        if (fsim_erase_sector(dev->flash, sector) != FSIM_STATUS_OK) {
            return -EIO;
        }
    }
    return 0;
}

const struct flash_parameters *flash_get_parameters(const struct device *dev)
{
    return dev == NULL ? NULL : &dev->parameters;
}

size_t flash_get_write_block_size(const struct device *dev)
{
    return dev == NULL ? 0U : dev->parameters.write_block_size;
}

int flash_get_page_info_by_offs(const struct device *dev, off_t offset,
                                struct flash_pages_info *info)
{
    if (!flash_range_is_on_device(dev, offset, 1U) || info == NULL) {
        return -EINVAL;
    }
    const size_t sector = (size_t)offset / dev->sector_size_bytes;
    *info = (struct flash_pages_info){
        .start_offset = (off_t)(sector * dev->sector_size_bytes),
        .size = dev->sector_size_bytes,
        .index = (uint32_t)sector,
    };
    return 0;
}

int flash_write_protection_set(const struct device *dev, bool enable)
{
    (void)enable;
    return dev == NULL ? -EINVAL : 0;
}

int flash_erase(const struct device *dev, off_t offset, size_t size)
{
    return flash_flatten(dev, offset, size);
}
