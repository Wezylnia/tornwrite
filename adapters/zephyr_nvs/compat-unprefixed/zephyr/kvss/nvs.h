/* NVS API of the Zephyr trees that predate nvs_mount: their header is fs/nvs.h, which declares
 * nvs_init. nvs_mount attaches the adapter's device through nvs_init, in prefix_tree_attach.c. */
#ifndef ZEPHYR_NVS_COMPAT_UNPREFIXED_ZEPHYR_KVSS_NVS_H
#define ZEPHYR_NVS_COMPAT_UNPREFIXED_ZEPHYR_KVSS_NVS_H

#include <fs/nvs.h>

int zephyr_nvs_prefix_attach(struct nvs_fs *fs, struct device *device);

static inline int nvs_mount(struct nvs_fs *fs)
{
    return zephyr_nvs_prefix_attach(fs, fs->flash_device);
}

#endif
