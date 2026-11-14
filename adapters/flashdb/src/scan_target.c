#include <stdbool.h>

#include <flashdb_kv/flashdb_kv.h>
#include <flashdb_kv/scan_target.h>

static bool flashdb_scan_supports_geometry(const struct fsim_geometry *geometry)
{
    return flashdb_kv_supports_geometry(geometry);
}

static enum scan_status flashdb_scan_create(struct fsim_device *device, void **adapter_out)
{
    struct flashdb_kv *adapter = NULL;
    if (flashdb_kv_create(device, &adapter) != FLASHDB_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void flashdb_scan_destroy(void *adapter)
{
    flashdb_kv_destroy(adapter);
}

static enum scan_status flashdb_scan_format_and_mount(void *adapter)
{
    return flashdb_kv_format(adapter) == FLASHDB_KV_STATUS_OK ? SCAN_STATUS_OK
                                                              : SCAN_STATUS_DEVICE_ERROR;
}

static enum scan_status flashdb_scan_mount(void *adapter)
{
    return flashdb_kv_mount(adapter) == FLASHDB_KV_STATUS_OK ? SCAN_STATUS_OK
                                                             : SCAN_STATUS_DEVICE_ERROR;
}

static struct kv_store flashdb_scan_as_store(void *adapter)
{
    return flashdb_kv_as_store(adapter);
}

static enum scan_status flashdb_scan_suspend(void *adapter)
{
    return flashdb_kv_suspend(adapter) == FLASHDB_KV_STATUS_OK ? SCAN_STATUS_OK
                                                               : SCAN_STATUS_INVALID_ARGUMENT;
}

static enum scan_status flashdb_scan_resume(void *adapter)
{
    return flashdb_kv_resume(adapter) == FLASHDB_KV_STATUS_OK ? SCAN_STATUS_OK
                                                              : SCAN_STATUS_DEVICE_ERROR;
}

static const struct scan_target flashdb_scan_target_value = {
    .name = "flashdb",
    .supports_geometry = flashdb_scan_supports_geometry,
    .create = flashdb_scan_create,
    .destroy = flashdb_scan_destroy,
    .format_and_mount = flashdb_scan_format_and_mount,
    .mount = flashdb_scan_mount,
    .as_store = flashdb_scan_as_store,
    .static_binding = true,
    .suspend = flashdb_scan_suspend,
    .resume = flashdb_scan_resume,
};

const struct scan_target *flashdb_scan_target(void)
{
    return &flashdb_scan_target_value;
}
