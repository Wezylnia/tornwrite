/* Attaches a flash device through the NVS of the Zephyr trees that predate nvs_mount. Those trees
 * attach the device inside nvs_init, which looks it up by the name it is given with
 * device_get_binding. This file answers that lookup with the device of the call in progress only:
 * the binding is set before nvs_init and cleared when it returns, so no adapter keeps one. */

#include <errno.h>
#include <stddef.h>
#include <string.h>

struct device;
struct nvs_fs;

/* The entry point of the NVS of the tree, declared as its fs/nvs.h declares it. */
int nvs_init(struct nvs_fs *fs, const char *dev_name);

#define ZEPHYR_NVS_PREFIX_ATTACH_NAME "zephyr_nvs_flash"

/* The device that the call in progress attaches; NULL outside an attach. */
static struct device *zephyr_nvs_prefix_bound_device = NULL;

struct device *device_get_binding(const char *name)
{
    if (name == NULL || strcmp(name, ZEPHYR_NVS_PREFIX_ATTACH_NAME) != 0) {
        return NULL;
    }
    return zephyr_nvs_prefix_bound_device;
}

int zephyr_nvs_prefix_attach(struct nvs_fs *fs, struct device *device)
{
    if (fs == NULL || device == NULL) {
        return -EINVAL;
    }
    if (zephyr_nvs_prefix_bound_device != NULL) {
        return -EBUSY;
    }
    zephyr_nvs_prefix_bound_device = device;
    const int rc = nvs_init(fs, ZEPHYR_NVS_PREFIX_ATTACH_NAME);
    zephyr_nvs_prefix_bound_device = NULL;
    return rc;
}
