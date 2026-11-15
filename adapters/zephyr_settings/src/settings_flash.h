#ifndef ZEPHYR_SETTINGS_KV_SETTINGS_FLASH_H
#define ZEPHYR_SETTINGS_KV_SETTINGS_FLASH_H

#include <stdbool.h>
#include <stddef.h>

#include <flashsim/flashsim.h>
#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>

/* The flash device of the adapter: the simulated flash, its layout, the driver parameters that FCB
 * reads, and the one flash area of the device, which covers all of it. The adapter embeds one and
 * never copies it, because the flash area refers back to it. */
struct device {
    struct fsim_device *flash;
    size_t sector_size_bytes;
    size_t sector_count;
    struct flash_parameters parameters;
    struct flash_area area;
};

/* Fills `device_out` for `flash`, which the device borrows, and returns true. Returns false, and
 * leaves `device_out` unchanged, for a NULL argument, a flash whose read unit is not one byte, or a
 * geometry that cannot be read. */
bool settings_flash_device_init(struct fsim_device *flash, struct device *device_out);

/* Makes `device` the flash that the flash areas open. Returns false, and binds nothing, while
 * another device is bound. */
bool settings_flash_bind(struct device *device);

/* Releases the binding when `device` is the bound device; otherwise does nothing. */
void settings_flash_unbind(const struct device *device);

#endif
