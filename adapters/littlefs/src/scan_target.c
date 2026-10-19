#include <littlefs_kv/littlefs_kv.h>
#include <littlefs_kv/scan_target.h>

enum {
    LFS_SCAN_BLOCK_SIZE_BYTES = 256,
    LFS_SCAN_BLOCK_COUNT = 8,
    LFS_SCAN_READ_SIZE_BYTES = 16,
    LFS_SCAN_PROGRAM_SIZE_BYTES = 16
};

static enum scan_status lfs_scan_create(struct fsim_device *device, void **adapter_out)
{
    const struct lfs_kv_geometry geometry = {
        .block_size_bytes = LFS_SCAN_BLOCK_SIZE_BYTES,
        .block_count = LFS_SCAN_BLOCK_COUNT,
        .read_size_bytes = LFS_SCAN_READ_SIZE_BYTES,
        .program_size_bytes = LFS_SCAN_PROGRAM_SIZE_BYTES,
    };
    struct lfs_kv *adapter = NULL;
    if (lfs_kv_create(device, &geometry, &adapter) != LFS_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void lfs_scan_destroy(void *adapter)
{
    lfs_kv_destroy(adapter);
}

static enum scan_status lfs_scan_format_and_mount(void *adapter)
{
    return lfs_kv_format_and_mount(adapter) == LFS_KV_STATUS_OK ? SCAN_STATUS_OK
                                                                : SCAN_STATUS_DEVICE_ERROR;
}

static enum scan_status lfs_scan_mount(void *adapter)
{
    return lfs_kv_mount(adapter) == LFS_KV_STATUS_OK ? SCAN_STATUS_OK : SCAN_STATUS_DEVICE_ERROR;
}

static struct kv_store lfs_scan_as_store(void *adapter)
{
    return lfs_kv_as_store(adapter);
}

static const struct scan_target lfs_scan_target = {
    .name = "littlefs",
    .flash_geometry =
        {
            .sector_size_bytes = LFS_SCAN_BLOCK_SIZE_BYTES,
            .sector_count = LFS_SCAN_BLOCK_COUNT,
            .read_unit_bytes = LFS_SCAN_READ_SIZE_BYTES,
            .program_unit_bytes = LFS_SCAN_PROGRAM_SIZE_BYTES,
        },
    .create = lfs_scan_create,
    .destroy = lfs_scan_destroy,
    .format_and_mount = lfs_scan_format_and_mount,
    .mount = lfs_scan_mount,
    .as_store = lfs_scan_as_store,
};

const struct scan_target *lfs_kv_scan_target(void)
{
    return &lfs_scan_target;
}
