#include <stdbool.h>

#include <spiffs_kv/scan_target.h>
#include <spiffs_kv/spiffs_kv.h>

static bool spiffs_scan_supports_geometry(const struct fsim_geometry *geometry)
{
    return geometry->sector_size_bytes == SPIFFS_KV_SECTOR_SIZE_BYTES &&
           geometry->sector_count == SPIFFS_KV_SECTOR_COUNT &&
           geometry->program_unit_bytes == SPIFFS_KV_PROGRAM_UNIT_BYTES;
}

static enum scan_status spiffs_scan_create(struct fsim_device *device, void **adapter_out)
{
    struct spiffs_kv *adapter = NULL;
    if (spiffs_kv_create(device, &adapter) != SPIFFS_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void spiffs_scan_destroy(void *adapter)
{
    spiffs_kv_destroy(adapter);
}

static enum scan_status spiffs_scan_format_and_mount(void *adapter)
{
    return spiffs_kv_format(adapter) == SPIFFS_KV_STATUS_OK ? SCAN_STATUS_OK
                                                            : SCAN_STATUS_DEVICE_ERROR;
}

static enum scan_status spiffs_scan_mount(void *adapter)
{
    return spiffs_kv_mount(adapter) == SPIFFS_KV_STATUS_OK ? SCAN_STATUS_OK
                                                           : SCAN_STATUS_DEVICE_ERROR;
}

static struct kv_store spiffs_scan_as_store(void *adapter)
{
    return spiffs_kv_as_store(adapter);
}

static const struct scan_target spiffs_scan_target_value = {
    .name = "spiffs",
    .supports_geometry = spiffs_scan_supports_geometry,
    .create = spiffs_scan_create,
    .destroy = spiffs_scan_destroy,
    .format_and_mount = spiffs_scan_format_and_mount,
    .mount = spiffs_scan_mount,
    .as_store = spiffs_scan_as_store,
};

const struct scan_target *spiffs_scan_target(void)
{
    return &spiffs_scan_target_value;
}
