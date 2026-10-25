#ifndef ZMS_KV_FLASH_DEVICE_H
#define ZMS_KV_FLASH_DEVICE_H

#include <stddef.h>

#include <flashsim/flashsim.h>
#include <zephyr/drivers/flash.h>
#include <zms_kv/zms_kv.h>

/* The Zephyr flash device that ZMS reads and writes through. The flash driver calls of
 * <zephyr/drivers/flash.h> act on `flash`: a sector is one flash page, the write block is the
 * program unit, the erased value is 0xFF, and the device has the explicit erase capability. */
struct device {
    struct fsim_device *flash;
    size_t sector_size_bytes;
    size_t sector_count;
    struct flash_parameters parameters;
};

/* Fills `device_out` for `flash`, which the device borrows. ZMS reads byte ranges at any offset, so
 * the flash must read single bytes. Returns INVALID_ARGUMENT, leaving `device_out` unchanged, for a
 * NULL argument, a flash whose read unit is not one byte, or a geometry that cannot be read. */
ZMS_KV_WARN_UNUSED_RESULT enum zms_kv_status zms_flash_device_init(struct fsim_device *flash,
                                                                   struct device *device_out);

#endif
