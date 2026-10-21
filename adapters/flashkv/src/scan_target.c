#include <stdbool.h>

#include <flashkv_kv/flashkv_kv.h>
#include <flashkv_kv/scan_target.h>

/* The comparison geometry, the only one the target offers to the campaign. */
#define FLASHKV_SCAN_SECTOR_SIZE_BYTES  4096U
#define FLASHKV_SCAN_SECTOR_COUNT       16U
#define FLASHKV_SCAN_READ_UNIT_BYTES    1U
#define FLASHKV_SCAN_PROGRAM_UNIT_BYTES 1U

static bool flashkv_scan_supports_geometry(const struct fsim_geometry *geometry)
{
    return geometry->sector_size_bytes == FLASHKV_SCAN_SECTOR_SIZE_BYTES &&
           geometry->sector_count == FLASHKV_SCAN_SECTOR_COUNT &&
           geometry->read_unit_bytes == FLASHKV_SCAN_READ_UNIT_BYTES &&
           geometry->program_unit_bytes == FLASHKV_SCAN_PROGRAM_UNIT_BYTES;
}

static enum scan_status flashkv_scan_create(struct fsim_device *device, void **adapter_out)
{
    struct flashkv_kv *adapter = NULL;
    if (flashkv_kv_create(device, &adapter) != FLASHKV_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void flashkv_scan_destroy(void *adapter)
{
    flashkv_kv_destroy(adapter);
}

static enum scan_status flashkv_scan_format_and_mount(void *adapter)
{
    return flashkv_kv_format(adapter) == FLASHKV_KV_STATUS_OK ? SCAN_STATUS_OK
                                                              : SCAN_STATUS_DEVICE_ERROR;
}

static enum scan_status flashkv_scan_mount(void *adapter)
{
    return flashkv_kv_mount(adapter) == FLASHKV_KV_STATUS_OK ? SCAN_STATUS_OK
                                                             : SCAN_STATUS_DEVICE_ERROR;
}

static struct kv_store flashkv_scan_as_store(void *adapter)
{
    return flashkv_kv_as_store(adapter);
}

static const struct scan_target flashkv_scan_target_value = {
    .name = "flashkv",
    .supports_geometry = flashkv_scan_supports_geometry,
    .create = flashkv_scan_create,
    .destroy = flashkv_scan_destroy,
    .format_and_mount = flashkv_scan_format_and_mount,
    .mount = flashkv_scan_mount,
    .as_store = flashkv_scan_as_store,
};

const struct scan_target *flashkv_scan_target(void)
{
    return &flashkv_scan_target_value;
}
