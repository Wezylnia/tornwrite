#include <stdbool.h>

#include <spiffs_kv/scan_target.h>
#include <spiffs_kv/spiffs_kv.h>

static enum scan_status spiffs_scan_create_adapter(struct fsim_device *device, void **adapter_out,
                                                   bool check_on_mount)
{
    struct spiffs_kv *adapter = NULL;
    const enum spiffs_kv_status status = check_on_mount
                                             ? spiffs_kv_create_with_check(device, &adapter)
                                             : spiffs_kv_create(device, &adapter);
    if (status != SPIFFS_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static enum scan_status spiffs_scan_create(struct fsim_device *device, void **adapter_out)
{
    return spiffs_scan_create_adapter(device, adapter_out, false);
}

static enum scan_status spiffs_check_scan_create(struct fsim_device *device, void **adapter_out)
{
    return spiffs_scan_create_adapter(device, adapter_out, true);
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
    .supports_geometry = spiffs_kv_supports_geometry,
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

static const struct scan_target spiffs_check_scan_target_value = {
    .name = "spiffs_check",
    .supports_geometry = spiffs_kv_supports_geometry,
    .create = spiffs_check_scan_create,
    .destroy = spiffs_scan_destroy,
    .format_and_mount = spiffs_scan_format_and_mount,
    .mount = spiffs_scan_mount,
    .as_store = spiffs_scan_as_store,
};

const struct scan_target *spiffs_check_scan_target(void)
{
    return &spiffs_check_scan_target_value;
}
