#ifndef ZEPHYR_NVS_COMPAT_ZEPHYR_DEVICE_H
#define ZEPHYR_NVS_COMPAT_ZEPHYR_DEVICE_H

/* NVS keeps a pointer to its flash device and passes it to the flash driver calls. The device is
 * defined by the adapter's flash driver (zephyr_nvs_kv/flash_device.h). */

struct device;

#endif
