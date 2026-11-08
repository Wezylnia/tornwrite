#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <esp_idf_nvs_kv/esp_idf_nvs_kv.h>
#include <esp_idf_nvs_kv/partition.h>
#include <nvs.h>
#include <nvs_flash.h>

/* The namespace that holds the adapter's entries. */
#define ESP_IDF_NVS_KV_NAMESPACE "kv"

/* A key byte is written as two hexadecimal digits of four bits each. */
#define ESP_IDF_NVS_KV_HEX_DIGIT_BITS 4U
#define ESP_IDF_NVS_KV_HEX_DIGIT_MASK 0x0FU
enum { ESP_IDF_NVS_KV_NAME_CAPACITY = (2 * ESP_IDF_NVS_KV_MAX_KEY_BYTES) + 1 };

struct esp_idf_nvs_kv {
    struct fsim_device *device;
    const esp_partition_t *partition;
    /* The handle of the open namespace; 0, which NVS never hands out, while none is open. */
    nvs_handle_t handle;
    uint8_t value[ESP_IDF_NVS_KV_MAX_VALUE_BYTES];
    /* True after a call reported ESP_ERR_NVS_INVALID_STATE, until the namespace is opened again. */
    bool reinitialise_pending;
};

enum esp_idf_nvs_kv_status esp_idf_nvs_kv_create(struct fsim_device *device,
                                                 struct esp_idf_nvs_kv **adapter_out)
{
    if (adapter_out == NULL) {
        return ESP_IDF_NVS_KV_STATUS_INVALID_ARGUMENT;
    }
    *adapter_out = NULL;
    if (device == NULL) {
        return ESP_IDF_NVS_KV_STATUS_INVALID_ARGUMENT;
    }
    struct esp_idf_nvs_kv *adapter = calloc(1U, sizeof(*adapter));
    if (adapter == NULL) {
        return ESP_IDF_NVS_KV_STATUS_NO_MEMORY;
    }
    const enum esp_idf_nvs_partition_status status =
        esp_idf_nvs_partition_bind(device, &adapter->partition);
    if (status != ESP_IDF_NVS_PARTITION_STATUS_OK) {
        free(adapter);
        return status == ESP_IDF_NVS_PARTITION_STATUS_BUSY ? ESP_IDF_NVS_KV_STATUS_BUSY
                                                           : ESP_IDF_NVS_KV_STATUS_INVALID_ARGUMENT;
    }
    adapter->device = device;
    *adapter_out = adapter;
    return ESP_IDF_NVS_KV_STATUS_OK;
}

/* Closes the namespace and deinitialises NVS. Neither call touches the flash. */
static void esp_idf_nvs_kv_unmount(struct esp_idf_nvs_kv *adapter)
{
    nvs_close(adapter->handle);
    adapter->handle = 0U;
    /* NVS returns ESP_ERR_NVS_NOT_INITIALIZED for a partition that is not initialised, which leaves
     * nothing to release. */
    (void)nvs_flash_deinit_partition(ESP_IDF_NVS_PARTITION_LABEL);
}

enum esp_idf_nvs_kv_status esp_idf_nvs_kv_mount(struct esp_idf_nvs_kv *adapter)
{
    if (adapter == NULL) {
        return ESP_IDF_NVS_KV_STATUS_INVALID_ARGUMENT;
    }
    esp_idf_nvs_kv_unmount(adapter);
    if (nvs_flash_init_partition(ESP_IDF_NVS_PARTITION_LABEL) != ESP_OK) {
        return ESP_IDF_NVS_KV_STATUS_LIBRARY_ERROR;
    }
    nvs_handle_t handle = 0U;
    if (nvs_open_from_partition(ESP_IDF_NVS_PARTITION_LABEL, ESP_IDF_NVS_KV_NAMESPACE,
                                NVS_READWRITE, &handle) != ESP_OK) {
        esp_idf_nvs_kv_unmount(adapter);
        return ESP_IDF_NVS_KV_STATUS_LIBRARY_ERROR;
    }
    adapter->handle = handle;
    adapter->reinitialise_pending = false;
    return ESP_IDF_NVS_KV_STATUS_OK;
}

enum esp_idf_nvs_kv_status esp_idf_nvs_kv_format(struct esp_idf_nvs_kv *adapter)
{
    if (adapter == NULL) {
        return ESP_IDF_NVS_KV_STATUS_INVALID_ARGUMENT;
    }
    esp_idf_nvs_kv_unmount(adapter);
    if (nvs_flash_erase_partition_ptr(adapter->partition) != ESP_OK) {
        return ESP_IDF_NVS_KV_STATUS_LIBRARY_ERROR;
    }
    return esp_idf_nvs_kv_mount(adapter);
}

void esp_idf_nvs_kv_destroy(struct esp_idf_nvs_kv *adapter)
{
    if (adapter == NULL) {
        return;
    }
    esp_idf_nvs_kv_unmount(adapter);
    esp_idf_nvs_partition_unbind(adapter->partition);
    free(adapter);
}

/* Writes the key bytes as lowercase hexadecimal, the NVS name of the key. Returns false for a NULL,
 * empty or oversized key. */
static bool esp_idf_nvs_kv_name(const uint8_t *key, size_t key_length_bytes,
                                char name[ESP_IDF_NVS_KV_NAME_CAPACITY])
{
    static const char digits[] = "0123456789abcdef";
    if (key == NULL || key_length_bytes == 0U || key_length_bytes > ESP_IDF_NVS_KV_MAX_KEY_BYTES) {
        return false;
    }
    for (size_t index = 0U; index < key_length_bytes; ++index) {
        name[2U * index] = digits[(size_t)(key[index] >> ESP_IDF_NVS_KV_HEX_DIGIT_BITS)];
        name[(2U * index) + 1U] = digits[(size_t)(key[index] & ESP_IDF_NVS_KV_HEX_DIGIT_MASK)];
    }
    name[2U * key_length_bytes] = '\0';
    return true;
}

/* Records that NVS reported ESP_ERR_NVS_INVALID_STATE. NVS refuses the writes of that page until it
 * is initialised again, as nvs.h states for the status. Only put and get record it: nvs_erase_key
 * finds its entry through a lookup that reports an invalid page as not found, and nvs_commit
 * returns ESP_OK without a storage call (NVSHandleSimple::commit). */
static void esp_idf_nvs_kv_note_status(struct esp_idf_nvs_kv *adapter, esp_err_t status)
{
    if (status == ESP_ERR_NVS_INVALID_STATE) {
        adapter->reinitialise_pending = true;
    }
}

/* Initialises NVS and opens the namespace again when an earlier call reported INVALID_STATE. The
 * call that reported it is not retried. Returns false when the namespace cannot be opened. */
static bool esp_idf_nvs_kv_reinitialise_if_pending(struct esp_idf_nvs_kv *adapter)
{
    return !adapter->reinitialise_pending ||
           esp_idf_nvs_kv_mount(adapter) == ESP_IDF_NVS_KV_STATUS_OK;
}

static enum kv_status esp_idf_nvs_kv_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                         const uint8_t *value, size_t value_length_bytes)
{
    struct esp_idf_nvs_kv *adapter = context;
    char name[ESP_IDF_NVS_KV_NAME_CAPACITY];
    if (adapter == NULL || value == NULL || value_length_bytes == 0U ||
        value_length_bytes > ESP_IDF_NVS_KV_MAX_VALUE_BYTES ||
        !esp_idf_nvs_kv_name(key, key_length_bytes, name)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    if (!esp_idf_nvs_kv_reinitialise_if_pending(adapter)) {
        return KV_STATUS_IO_ERROR;
    }
    esp_err_t status = nvs_set_blob(adapter->handle, name, value, value_length_bytes);
    if (status == ESP_OK) {
        status = nvs_commit(adapter->handle);
    }
    esp_idf_nvs_kv_note_status(adapter, status);
    switch (status) {
    case ESP_OK:
        return KV_STATUS_OK;
    case ESP_ERR_NVS_NOT_ENOUGH_SPACE:
        return KV_STATUS_NO_SPACE;
    case ESP_ERR_NO_MEM:
        return KV_STATUS_NO_MEMORY;
    default:
        return KV_STATUS_IO_ERROR;
    }
}

static enum kv_status esp_idf_nvs_kv_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                         uint8_t *value, size_t value_capacity_bytes,
                                         size_t *value_length_out)
{
    struct esp_idf_nvs_kv *adapter = context;
    char name[ESP_IDF_NVS_KV_NAME_CAPACITY];
    if (adapter == NULL || value_length_out == NULL ||
        (value == NULL && value_capacity_bytes > 0U) ||
        !esp_idf_nvs_kv_name(key, key_length_bytes, name)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    if (!esp_idf_nvs_kv_reinitialise_if_pending(adapter)) {
        return KV_STATUS_IO_ERROR;
    }
    size_t length = sizeof(adapter->value);
    const esp_err_t status = nvs_get_blob(adapter->handle, name, adapter->value, &length);
    esp_idf_nvs_kv_note_status(adapter, status);
    if (status == ESP_ERR_NVS_NOT_FOUND) {
        return KV_STATUS_NOT_FOUND;
    }
    if (status != ESP_OK) {
        return KV_STATUS_IO_ERROR;
    }
    if (length > value_capacity_bytes) {
        return KV_STATUS_BUFFER_TOO_SMALL;
    }
    if (length > 0U) {
        memcpy(value, adapter->value, length);
    }
    *value_length_out = length;
    return KV_STATUS_OK;
}

static enum kv_status esp_idf_nvs_kv_remove(void *context, const uint8_t *key,
                                            size_t key_length_bytes)
{
    struct esp_idf_nvs_kv *adapter = context;
    char name[ESP_IDF_NVS_KV_NAME_CAPACITY];
    if (adapter == NULL || !esp_idf_nvs_kv_name(key, key_length_bytes, name)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    if (!esp_idf_nvs_kv_reinitialise_if_pending(adapter)) {
        return KV_STATUS_IO_ERROR;
    }
    const esp_err_t status = nvs_erase_key(adapter->handle, name);
    if (status == ESP_ERR_NVS_NOT_FOUND) {
        return KV_STATUS_NOT_FOUND;
    }
    if (status != ESP_OK) {
        return KV_STATUS_IO_ERROR;
    }
    const esp_err_t commit = nvs_commit(adapter->handle);
    return commit == ESP_OK ? KV_STATUS_OK : KV_STATUS_IO_ERROR;
}

static enum kv_status esp_idf_nvs_kv_sync(void *context)
{
    struct esp_idf_nvs_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    if (!esp_idf_nvs_kv_reinitialise_if_pending(adapter)) {
        return KV_STATUS_IO_ERROR;
    }
    const esp_err_t status = nvs_commit(adapter->handle);
    return status == ESP_OK ? KV_STATUS_OK : KV_STATUS_IO_ERROR;
}

static enum kv_status esp_idf_nvs_kv_reopen(void *context)
{
    struct esp_idf_nvs_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    bool interrupted = false;
    if (fsim_device_is_interrupted(adapter->device, &interrupted) != FSIM_STATUS_OK ||
        (interrupted && fsim_device_reopen(adapter->device) != FSIM_STATUS_OK)) {
        return KV_STATUS_IO_ERROR;
    }
    return esp_idf_nvs_kv_mount(adapter) == ESP_IDF_NVS_KV_STATUS_OK ? KV_STATUS_OK
                                                                     : KV_STATUS_IO_ERROR;
}

struct kv_store esp_idf_nvs_kv_as_store(struct esp_idf_nvs_kv *adapter)
{
    return (struct kv_store){
        .context = adapter,
        .put = esp_idf_nvs_kv_put,
        .get = esp_idf_nvs_kv_get,
        .remove = esp_idf_nvs_kv_remove,
        .sync = esp_idf_nvs_kv_sync,
        .reopen = esp_idf_nvs_kv_reopen,
    };
}
