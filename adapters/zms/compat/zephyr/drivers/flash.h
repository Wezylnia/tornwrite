#ifndef ZMS_KV_COMPAT_ZEPHYR_DRIVERS_FLASH_H
#define ZMS_KV_COMPAT_ZEPHYR_DRIVERS_FLASH_H

/* The flash driver interface of Zephyr that ZMS calls, with Zephyr's signatures. The adapter's
 * flash driver (adapters/zms/src/flash_device.c) implements it on a flashsim device. Every call
 * returns 0 on success or a negative errno value. The driver defines each call under the prefix
 * zms_flash_device_, and the macros below give the calls Zephyr's names, so a program can link both
 * ZMS and the Zephyr NVS adapter, whose driver defines Zephyr's names itself. */

#include <stddef.h>
#include <stdint.h>

#include <sys/types.h>
#include <zephyr/device.h>

/* The erase capability that ZMS tests: the driver erases a region explicitly with flash_erase. */
#define FLASH_ERASE_C_EXPLICIT (1U << 0)

/* The fields of Zephyr's flash parameters that ZMS reads. */
struct flash_parameters {
    size_t write_block_size;
    uint8_t erase_value;
    uint32_t erase_cap;
};

struct flash_pages_info {
    off_t start_offset;
    size_t size;
    uint32_t index;
};

static inline uint32_t flash_params_get_erase_cap(const struct flash_parameters *params)
{
    return params->erase_cap;
}

#define flash_read                  zms_flash_device_read
#define flash_write                 zms_flash_device_write
#define flash_erase                 zms_flash_device_erase
#define flash_get_parameters        zms_flash_device_get_parameters
#define flash_get_page_info_by_offs zms_flash_device_get_page_info_by_offs

int zms_flash_device_read(const struct device *dev, off_t offset, void *data, size_t len);
int zms_flash_device_write(const struct device *dev, off_t offset, const void *data, size_t len);

/* Erases the region, which must cover whole sectors. */
int zms_flash_device_erase(const struct device *dev, off_t offset, size_t size);

const struct flash_parameters *zms_flash_device_get_parameters(const struct device *dev);
int zms_flash_device_get_page_info_by_offs(const struct device *dev, off_t offset,
                                           struct flash_pages_info *info);

#endif
