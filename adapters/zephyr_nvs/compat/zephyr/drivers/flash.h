#ifndef ZEPHYR_NVS_COMPAT_ZEPHYR_DRIVERS_FLASH_H
#define ZEPHYR_NVS_COMPAT_ZEPHYR_DRIVERS_FLASH_H

/* The flash driver interface of Zephyr that NVS calls, with Zephyr's signatures. The adapter's
 * flash driver (adapters/zephyr_nvs/src/flash_device.c) implements it on a flashsim device. Every
 * call returns 0 on success or a negative errno value. */

#include <stddef.h>
#include <stdint.h>

#include <sys/types.h>
#include <zephyr/device.h>

/* The fields of Zephyr's flash parameters that NVS reads. */
struct flash_parameters {
    size_t write_block_size;
    uint8_t erase_value;
};

struct flash_pages_info {
    off_t start_offset;
    size_t size;
    uint32_t index;
};

int flash_read(const struct device *dev, off_t offset, void *data, size_t len);
int flash_write(const struct device *dev, off_t offset, const void *data, size_t len);

/* Brings the region to the erased state; on NOR flash this erases every page it covers. */
int flash_flatten(const struct device *dev, off_t offset, size_t size);

const struct flash_parameters *flash_get_parameters(const struct device *dev);
size_t flash_get_write_block_size(const struct device *dev);
int flash_get_page_info_by_offs(const struct device *dev, off_t offset,
                                struct flash_pages_info *info);

#endif
