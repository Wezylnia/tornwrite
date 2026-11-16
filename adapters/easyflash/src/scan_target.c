#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <easyflash_kv/easyflash_kv.h>
#include <easyflash_kv/scan_target.h>

static bool easyflash_scan_supports_geometry(const struct fsim_geometry *geometry)
{
    return easyflash_kv_supports_geometry(geometry);
}

static enum scan_status easyflash_scan_create(struct fsim_device *device, void **adapter_out)
{
    struct easyflash_kv *adapter = NULL;
    if (easyflash_kv_create(device, &adapter) != EASYFLASH_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void easyflash_scan_destroy(void *adapter)
{
    easyflash_kv_destroy(adapter);
}

/* The start of the adapter formats a blank device, so a fresh target is formatted at its create.
 * A remount restarts the library on the bound device, which the store's reopen does. */
static enum scan_status easyflash_scan_mount(void *adapter)
{
    const struct kv_store store = easyflash_kv_as_store(adapter);
    return store.reopen(store.context) == KV_STATUS_OK ? SCAN_STATUS_OK : SCAN_STATUS_DEVICE_ERROR;
}

static enum scan_status easyflash_scan_format_and_mount(void *adapter)
{
    return easyflash_scan_mount(adapter);
}

static struct kv_store easyflash_scan_as_store(void *adapter)
{
    return easyflash_kv_as_store(adapter);
}

static const struct scan_target easyflash_scan_target_value = {
    .name = "easyflash",
    .supports_geometry = easyflash_scan_supports_geometry,
    .create = easyflash_scan_create,
    .destroy = easyflash_scan_destroy,
    .format_and_mount = easyflash_scan_format_and_mount,
    .mount = easyflash_scan_mount,
    .as_store = easyflash_scan_as_store,
    .static_binding = true,
};

const struct scan_target *easyflash_scan_target(void)
{
    return &easyflash_scan_target_value;
}
