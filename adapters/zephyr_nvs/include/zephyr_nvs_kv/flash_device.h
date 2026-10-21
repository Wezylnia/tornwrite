#ifndef ZEPHYR_NVS_KV_FLASH_DEVICE_H
#define ZEPHYR_NVS_KV_FLASH_DEVICE_H

#include <stddef.h>

#include <flashsim/flashsim.h>
#include <zephyr/drivers/flash.h>

#if defined(__GNUC__) || defined(__clang__)
#define ZEPHYR_NVS_KV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define ZEPHYR_NVS_KV_WARN_UNUSED_RESULT
#endif

/* Result of a Zephyr NVS adapter call. */
enum zephyr_nvs_kv_status {
    ZEPHYR_NVS_KV_STATUS_OK = 0,
    ZEPHYR_NVS_KV_STATUS_INVALID_ARGUMENT = -1,
    ZEPHYR_NVS_KV_STATUS_NO_MEMORY = -2,
    ZEPHYR_NVS_KV_STATUS_LIBRARY_ERROR = -3
};

/* The Zephyr flash device that NVS reads and writes through. The flash driver calls of
 * <zephyr/drivers/flash.h> act on `flash`: a page is one sector, the write block is the program
 * unit, and the erased value is 0xFF. */
struct device {
    struct fsim_device *flash;
    size_t sector_size_bytes;
    size_t sector_count;
    struct flash_parameters parameters;
};

/* Fills `device_out` for `flash`, which the device borrows. NVS reads byte ranges at any offset, so
 * the flash must read single bytes. Returns INVALID_ARGUMENT, leaving `device_out` unchanged, for a
 * NULL argument, a flash whose read unit is not one byte, or a geometry that cannot be read. */
ZEPHYR_NVS_KV_WARN_UNUSED_RESULT enum zephyr_nvs_kv_status
zephyr_nvs_flash_device_init(struct fsim_device *flash, struct device *device_out);

#endif
