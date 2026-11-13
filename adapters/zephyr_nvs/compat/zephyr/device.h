#ifndef ZEPHYR_NVS_COMPAT_ZEPHYR_DEVICE_H
#define ZEPHYR_NVS_COMPAT_ZEPHYR_DEVICE_H

/* NVS keeps a pointer to its flash device and passes it to the flash driver calls. The device is
 * defined by the adapter's flash driver (zephyr_nvs_kv/flash_device.h). */

struct device;

/* Looks up a device by name. Only the trees before nvs_mount call it, and the adapter answers it
 * in prefix_tree_attach.c. */
struct device *device_get_binding(const char *name);

#endif
