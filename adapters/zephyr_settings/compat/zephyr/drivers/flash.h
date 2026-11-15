#ifndef ZEPHYR_SETTINGS_COMPAT_ZEPHYR_DRIVERS_FLASH_H
#define ZEPHYR_SETTINGS_COMPAT_ZEPHYR_DRIVERS_FLASH_H

/* The flash parameters of Zephyr's <zephyr/drivers/flash.h> that FCB reads. The adapter names its
 * implementation zephyr_settings_flash_get_parameters (src/settings_flash.c): the Zephyr NVS
 * adapter defines flash_get_parameters, and both adapters link into one program. */

#include <stddef.h>
#include <stdint.h>

#include <zephyr/device.h>

struct flash_parameters {
    size_t write_block_size;
    uint8_t erase_value;
};

#define flash_get_parameters zephyr_settings_flash_get_parameters
const struct flash_parameters *flash_get_parameters(const struct device *dev);

#endif
