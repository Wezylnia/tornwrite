#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zms_kv/scan_target.h>
#include <zms_kv/zms_kv.h>

/* The flash layouts of the target, each with its program unit: 16 sectors of 4096 bytes programmed
 * one byte or four bytes at a time, 8 sectors of 256 bytes programmed 16 bytes at a time, and the
 * two layouts of the STM32F407 boards, 4 sectors of 16 Kbytes and 7 sectors of 128 Kbytes. */
struct zms_scan_layout {
    size_t sector_size_bytes;
    size_t sector_count;
    size_t program_unit_bytes;
};

static const struct zms_scan_layout zms_scan_layouts[] = {
    {4096U, 16U, 1U}, {4096U, 16U, 4U}, {256U, 8U, 16U}, {16384U, 4U, 1U}, {131072U, 7U, 1U},
};

/* The read unit of every layout: one byte. */
#define ZMS_SCAN_READ_UNIT_BYTES 1U

static bool zms_scan_supports_geometry(const struct fsim_geometry *geometry)
{
    const size_t layout_count = sizeof(zms_scan_layouts) / sizeof(zms_scan_layouts[0]);
    if (geometry->read_unit_bytes != ZMS_SCAN_READ_UNIT_BYTES) {
        return false;
    }
    for (size_t index = 0U; index < layout_count; ++index) {
        const struct zms_scan_layout *layout = &zms_scan_layouts[index];
        if (geometry->sector_size_bytes == layout->sector_size_bytes &&
            geometry->sector_count == layout->sector_count &&
            geometry->program_unit_bytes == layout->program_unit_bytes) {
            return true;
        }
    }
    return false;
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
