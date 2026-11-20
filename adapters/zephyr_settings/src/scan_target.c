#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr_settings_kv/scan_target.h>
#include <zephyr_settings_kv/zephyr_settings_kv.h>

/* The one flash layout of the target: 16 sectors of 4096 bytes, read and programmed one byte at a
 * time. */
#define ZEPHYR_SETTINGS_SCAN_SECTOR_BYTES 4096U
#define ZEPHYR_SETTINGS_SCAN_SECTOR_COUNT 16U
#define ZEPHYR_SETTINGS_SCAN_UNIT_BYTES   1U

static bool zephyr_settings_scan_supports_geometry(const struct fsim_geometry *geometry)
{
    return geometry->sector_size_bytes == ZEPHYR_SETTINGS_SCAN_SECTOR_BYTES &&
           geometry->sector_count == ZEPHYR_SETTINGS_SCAN_SECTOR_COUNT &&
           geometry->read_unit_bytes == ZEPHYR_SETTINGS_SCAN_UNIT_BYTES &&
           geometry->program_unit_bytes == ZEPHYR_SETTINGS_SCAN_UNIT_BYTES;
}

static enum scan_status zephyr_settings_scan_create(struct fsim_device *device, void **adapter_out)
{
    struct zephyr_settings_kv *adapter = NULL;
    if (zephyr_settings_kv_create(device, &adapter) != ZEPHYR_SETTINGS_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void zephyr_settings_scan_destroy(void *adapter)
{
    zephyr_settings_kv_destroy(adapter);
}

static enum scan_status zephyr_settings_scan_format_and_mount(void *adapter)
{
    return zephyr_settings_kv_format(adapter) == ZEPHYR_SETTINGS_KV_STATUS_OK
               ? SCAN_STATUS_OK
               : SCAN_STATUS_DEVICE_ERROR;
}

static enum scan_status zephyr_settings_scan_mount(void *adapter)
{
    const enum zephyr_settings_kv_status status = zephyr_settings_kv_mount(adapter);
    if (status == ZEPHYR_SETTINGS_KV_STATUS_READ_BUDGET_EXCEEDED) {
        return SCAN_STATUS_READ_BUDGET_EXCEEDED;
    }
    return status == ZEPHYR_SETTINGS_KV_STATUS_OK ? SCAN_STATUS_OK : SCAN_STATUS_DEVICE_ERROR;
}

static bool zephyr_settings_scan_read_budget_stall(const void *adapter,
                                                   struct scan_read_budget_stall *stall_out)
{
    struct zephyr_settings_kv_read_stall stall = {0U, 0U, 0U};
    if (!zephyr_settings_kv_last_read_stall(adapter, &stall)) {
        return false;
    }
    stall_out->budget_reads = (uint64_t)stall.budget_reads;
    stall_out->address_bytes = (uint64_t)stall.address_bytes;
    stall_out->length_bytes = (uint64_t)stall.length_bytes;
    return true;
}

static struct kv_store zephyr_settings_scan_as_store(void *adapter)
{
    return zephyr_settings_kv_as_store(adapter);
}

/* The plain preload plan of seed 0x20261018 on the target's layout: the update after 2038 filler
 * puts erases no sector, and the update after 2039 erases one sector that holds programmed bytes.
 * The count is pinned by tests/adapters/zephyr_settings/test_zephyr_settings_scan.c. */
static const struct scan_known_preload zephyr_settings_known_preload = {
    .workload_seed = UINT64_C(0x20261018),
    .filler_put_count = 2039U,
};

/* The settings subsystem keeps its store in global state, so one live instance holds the binding
 * and the target sets no suspend or resume: the nested sweep refuses it. */
static const struct scan_target zephyr_settings_scan_target_value = {
    .name = "zephyr_settings",
    .static_binding = true,
    .supports_geometry = zephyr_settings_scan_supports_geometry,
    .create = zephyr_settings_scan_create,
    .destroy = zephyr_settings_scan_destroy,
    .format_and_mount = zephyr_settings_scan_format_and_mount,
    .mount = zephyr_settings_scan_mount,
    .as_store = zephyr_settings_scan_as_store,
    .known_preload = &zephyr_settings_known_preload,
    .read_budget_stall = zephyr_settings_scan_read_budget_stall,
};

const struct scan_target *zephyr_settings_scan_target(void)
{
    return &zephyr_settings_scan_target_value;
}
