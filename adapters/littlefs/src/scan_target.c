#include <littlefs_kv/littlefs_kv.h>
#include <littlefs_kv/scan_target.h>

/* LittleFS needs its read and program sizes to divide the block size, and at least two blocks. */
static bool lfs_scan_supports_geometry(const struct fsim_geometry *geometry)
{
    return geometry->sector_size_bytes > 0U && geometry->sector_count >= 2U &&
           geometry->read_unit_bytes > 0U && geometry->program_unit_bytes > 0U &&
           geometry->sector_size_bytes % geometry->read_unit_bytes == 0U &&
           geometry->sector_size_bytes % geometry->program_unit_bytes == 0U;
}

static enum scan_status lfs_scan_create_with_put_mode(struct fsim_device *device,
                                                      enum lfs_kv_put_mode put_mode,
                                                      void **adapter_out)
{
    struct fsim_geometry flash_geometry = {0U, 0U, 0U, 0U};
    if (fsim_device_get_geometry(device, &flash_geometry) != FSIM_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    const struct lfs_kv_geometry geometry = {
        .block_size_bytes = flash_geometry.sector_size_bytes,
        .block_count = flash_geometry.sector_count,
        .read_size_bytes = flash_geometry.read_unit_bytes,
        .program_size_bytes = flash_geometry.program_unit_bytes,
    };
    struct lfs_kv *adapter = NULL;
    if (lfs_kv_create_with_put_mode(device, &geometry, put_mode, &adapter) != LFS_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static enum scan_status lfs_scan_create(struct fsim_device *device, void **adapter_out)
{
    return lfs_scan_create_with_put_mode(device, LFS_KV_PUT_STAGED, adapter_out);
}

static enum scan_status lfs_in_place_scan_create(struct fsim_device *device, void **adapter_out)
{
    return lfs_scan_create_with_put_mode(device, LFS_KV_PUT_IN_PLACE, adapter_out);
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

static const struct scan_target littlefs_scan_target_value = {
    .name = "littlefs",
    .supports_geometry = lfs_scan_supports_geometry,
    .create = lfs_scan_create,
    .destroy = lfs_scan_destroy,
    .format_and_mount = lfs_scan_format_and_mount,
    .mount = lfs_scan_mount,
    .as_store = lfs_scan_as_store,
};

const struct scan_target *littlefs_scan_target(void)
{
    return &littlefs_scan_target_value;
}

static const struct scan_target littlefs_in_place_scan_target_value = {
    .name = "littlefs_in_place",
    .supports_geometry = lfs_scan_supports_geometry,
    .create = lfs_in_place_scan_create,
    .destroy = lfs_scan_destroy,
    .format_and_mount = lfs_scan_format_and_mount,
    .mount = lfs_scan_mount,
    .as_store = lfs_scan_as_store,
};

const struct scan_target *littlefs_in_place_scan_target(void)
{
    return &littlefs_in_place_scan_target_value;
}

/* The cross-pair put keeps the keys in a directory of its own, which takes a metadata pair beside
 * the root pair. */
enum { LFS_CROSS_PAIR_MIN_SECTORS = 4 };

static bool lfs_cross_pair_scan_supports_geometry(const struct fsim_geometry *geometry)
{
    return lfs_scan_supports_geometry(geometry) &&
           geometry->sector_count >= (size_t)LFS_CROSS_PAIR_MIN_SECTORS;
}

static enum scan_status lfs_cross_pair_scan_create(struct fsim_device *device, void **adapter_out)
{
    return lfs_scan_create_with_put_mode(device, LFS_KV_PUT_CROSS_PAIR, adapter_out);
}

static const struct scan_target littlefs_cross_pair_scan_target_value = {
    .name = "littlefs_cross_pair",
    .supports_geometry = lfs_cross_pair_scan_supports_geometry,
    .create = lfs_cross_pair_scan_create,
    .destroy = lfs_scan_destroy,
    .format_and_mount = lfs_scan_format_and_mount,
    .mount = lfs_scan_mount,
    .as_store = lfs_scan_as_store,
};

const struct scan_target *littlefs_cross_pair_scan_target(void)
{
    return &littlefs_cross_pair_scan_target_value;
}
