#include <stdbool.h>

#include <esp_idf_nvs_kv/esp_idf_nvs_kv.h>
#include <esp_idf_nvs_kv/scan_target.h>

/* The flash layout of the target: 16 sectors of 4096 bytes, read and programmed one byte at a time.
 */
#define ESP_IDF_NVS_SCAN_SECTOR_SIZE_BYTES  4096U
#define ESP_IDF_NVS_SCAN_SECTOR_COUNT       16U
#define ESP_IDF_NVS_SCAN_READ_UNIT_BYTES    1U
#define ESP_IDF_NVS_SCAN_PROGRAM_UNIT_BYTES 1U

static bool esp_idf_nvs_scan_supports_geometry(const struct fsim_geometry *geometry)
{
    return geometry->sector_size_bytes == ESP_IDF_NVS_SCAN_SECTOR_SIZE_BYTES &&
           geometry->sector_count == ESP_IDF_NVS_SCAN_SECTOR_COUNT &&
           geometry->read_unit_bytes == ESP_IDF_NVS_SCAN_READ_UNIT_BYTES &&
           geometry->program_unit_bytes == ESP_IDF_NVS_SCAN_PROGRAM_UNIT_BYTES;
}

static enum scan_status esp_idf_nvs_scan_create(struct fsim_device *device, void **adapter_out)
{
    struct esp_idf_nvs_kv *adapter = NULL;
    if (esp_idf_nvs_kv_create(device, &adapter) != ESP_IDF_NVS_KV_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    *adapter_out = adapter;
    return SCAN_STATUS_OK;
}

static void esp_idf_nvs_scan_destroy(void *adapter)
{
    esp_idf_nvs_kv_destroy(adapter);
}

static enum scan_status esp_idf_nvs_scan_format_and_mount(void *adapter)
{
    return esp_idf_nvs_kv_format(adapter) == ESP_IDF_NVS_KV_STATUS_OK ? SCAN_STATUS_OK
                                                                      : SCAN_STATUS_DEVICE_ERROR;
}

static enum scan_status esp_idf_nvs_scan_mount(void *adapter)
{
    return esp_idf_nvs_kv_mount(adapter) == ESP_IDF_NVS_KV_STATUS_OK ? SCAN_STATUS_OK
                                                                     : SCAN_STATUS_DEVICE_ERROR;
}

static struct kv_store esp_idf_nvs_scan_as_store(void *adapter)
{
    return esp_idf_nvs_kv_as_store(adapter);
}

static const struct scan_target esp_idf_nvs_scan_target_value = {
    .name = "esp_idf_nvs",
    .supports_geometry = esp_idf_nvs_scan_supports_geometry,
    .create = esp_idf_nvs_scan_create,
    .destroy = esp_idf_nvs_scan_destroy,
    .format_and_mount = esp_idf_nvs_scan_format_and_mount,
    .mount = esp_idf_nvs_scan_mount,
    .as_store = esp_idf_nvs_scan_as_store,
    .static_binding = true,
};

const struct scan_target *esp_idf_nvs_scan_target(void)
{
    return &esp_idf_nvs_scan_target_value;
}
