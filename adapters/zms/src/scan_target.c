#include <stdbool.h>
#include <stddef.h>

#include <zms_kv/scan_target.h>
#include <zms_kv/zms_kv.h>

/* The flash layout of the target: 16 sectors of 4096 bytes, read and programmed one byte at a time.
 */
#define ZMS_SCAN_SECTOR_SIZE_BYTES  4096U
#define ZMS_SCAN_SECTOR_COUNT       16U
#define ZMS_SCAN_READ_UNIT_BYTES    1U
#define ZMS_SCAN_PROGRAM_UNIT_BYTES 1U

static bool zms_scan_supports_geometry(const struct fsim_geometry *geometry)
{
    return geometry->sector_size_bytes == ZMS_SCAN_SECTOR_SIZE_BYTES &&
           geometry->sector_count == ZMS_SCAN_SECTOR_COUNT &&
           geometry->read_unit_bytes == ZMS_SCAN_READ_UNIT_BYTES &&
           geometry->program_unit_bytes == ZMS_SCAN_PROGRAM_UNIT_BYTES;
}

static enum scan_status zms_scan_create(struct fsim_device *device, void **adapter_out)
{
    struct zms_kv *adapter = NULL;
    if (zms_kv_create(device, &adapter) != ZMS_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void zms_scan_destroy(void *adapter)
{
    zms_kv_destroy(adapter);
}

static enum scan_status zms_scan_format_and_mount(void *adapter)
{
    return zms_kv_format(adapter) == ZMS_KV_STATUS_OK ? SCAN_STATUS_OK : SCAN_STATUS_DEVICE_ERROR;
}

static enum scan_status zms_scan_mount(void *adapter)
{
    return zms_kv_mount(adapter) == ZMS_KV_STATUS_OK ? SCAN_STATUS_OK : SCAN_STATUS_DEVICE_ERROR;
}

/* ZMS ids are 32 bits wide, as the campaign's keys are, so the adapter's store needs no mapping. */
static struct kv_store zms_scan_as_store(void *adapter)
{
    return zms_kv_as_store(adapter);
}

static const struct scan_target zms_scan_target_value = {
    .name = "zms",
    .supports_geometry = zms_scan_supports_geometry,
    .create = zms_scan_create,
    .destroy = zms_scan_destroy,
    .format_and_mount = zms_scan_format_and_mount,
    .mount = zms_scan_mount,
    .as_store = zms_scan_as_store,
};

const struct scan_target *zms_scan_target(void)
{
    return &zms_scan_target_value;
}
