#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kvss/zms.h>
#include <zms_kv/flash_device.h>
#include <zms_kv/zms_kv.h>

/* ZMS reserves this id for its header entries: all of its bits are set. */
#define ZMS_KV_RESERVED_ID   0xFFFFFFFFU
#define ZMS_KV_BITS_PER_BYTE 8U

struct zms_kv {
    struct device flash_device;
    struct zms_fs fs;
    uint8_t value[ZMS_KV_MAX_VALUE_BYTES];
};

enum zms_kv_status zms_kv_create(struct fsim_device *device, struct zms_kv **adapter_out)
{
    if (adapter_out == NULL) {
        return ZMS_KV_STATUS_INVALID_ARGUMENT;
    }
    *adapter_out = NULL;
    struct device flash_device = {NULL, 0U, 0U, {0U, 0U, 0U}};
    const enum zms_kv_status status = zms_flash_device_init(device, &flash_device);
    if (status != ZMS_KV_STATUS_OK) {
        return status;
    }
    if (flash_device.sector_size_bytes > UINT32_MAX || flash_device.sector_count > UINT32_MAX) {
        return ZMS_KV_STATUS_INVALID_ARGUMENT;
    }
    struct zms_kv *adapter = calloc(1U, sizeof(*adapter));
    if (adapter == NULL) {
        return ZMS_KV_STATUS_NO_MEMORY;
    }
    adapter->flash_device = flash_device;
    *adapter_out = adapter;
    return ZMS_KV_STATUS_OK;
}

enum zms_kv_status zms_kv_mount(struct zms_kv *adapter)
{
    if (adapter == NULL) {
        return ZMS_KV_STATUS_INVALID_ARGUMENT;
    }
    adapter->fs.offset = 0;
    adapter->fs.flash_device = &adapter->flash_device;
    adapter->fs.flash_parameters = flash_get_parameters(&adapter->flash_device);
    adapter->fs.sector_size = (uint32_t)adapter->flash_device.sector_size_bytes;
    adapter->fs.sector_count = (uint32_t)adapter->flash_device.sector_count;
    k_mutex_init(&adapter->fs.zms_lock);
    return zms_mount(&adapter->fs) == 0 ? ZMS_KV_STATUS_OK : ZMS_KV_STATUS_LIBRARY_ERROR;
}

enum zms_kv_status zms_kv_format(struct zms_kv *adapter)
{
    if (adapter == NULL) {
        return ZMS_KV_STATUS_INVALID_ARGUMENT;
    }
    for (size_t sector = 0U; sector < adapter->flash_device.sector_count; ++sector) {
        if (fsim_erase_sector(adapter->flash_device.flash, sector) != FSIM_STATUS_OK) {
            return ZMS_KV_STATUS_LIBRARY_ERROR;
        }
    }
    return zms_kv_mount(adapter);
}

void zms_kv_destroy(struct zms_kv *adapter)
{
    free(adapter);
}

/* Reads a key as its ZMS id. Returns false for a key of another length or one that names the
 * reserved id. */
static bool zms_kv_id(const uint8_t *key, size_t key_length, uint32_t *id_out)
{
    if (key == NULL || key_length != ZMS_KV_KEY_BYTES) {
        return false;
    }
    uint32_t number = 0U;
    for (size_t index = key_length; index > 0U; --index) {
        number = (number << ZMS_KV_BITS_PER_BYTE) | key[index - 1U];
    }
    if (number == ZMS_KV_RESERVED_ID) {
        return false;
    }
    *id_out = number;
    return true;
}

static enum kv_status zms_kv_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                 const uint8_t *value, size_t value_length_bytes)
{
    struct zms_kv *adapter = context;
    uint32_t id = 0U;
    if (adapter == NULL || value == NULL || value_length_bytes == 0U ||
        value_length_bytes > ZMS_KV_MAX_VALUE_BYTES || !zms_kv_id(key, key_length_bytes, &id)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const ssize_t written = zms_write(&adapter->fs, id, value, value_length_bytes);
    if (written >= 0) {
        return KV_STATUS_OK;
    }
    return written == -ENOSPC ? KV_STATUS_NO_SPACE : KV_STATUS_IO_ERROR;
}

/* Reads the value of `id` into the adapter's buffer and sets `length_out` to its length. */
static enum kv_status zms_kv_read(struct zms_kv *adapter, uint32_t id, size_t *length_out)
{
    const ssize_t length = zms_read(&adapter->fs, id, adapter->value, sizeof(adapter->value));
    if (length == -ENOENT) {
        return KV_STATUS_NOT_FOUND;
    }
    if (length < 0 || (size_t)length > sizeof(adapter->value)) {
        return KV_STATUS_IO_ERROR;
    }
    *length_out = (size_t)length;
    return KV_STATUS_OK;
}

static enum kv_status zms_kv_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                 uint8_t *value, size_t value_capacity_bytes,
                                 size_t *value_length_out)
{
    struct zms_kv *adapter = context;
    uint32_t id = 0U;
    if (adapter == NULL || value_length_out == NULL ||
        (value == NULL && value_capacity_bytes > 0U) || !zms_kv_id(key, key_length_bytes, &id)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    size_t length = 0U;
    const enum kv_status status = zms_kv_read(adapter, id, &length);
    if (status != KV_STATUS_OK) {
        return status;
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

static enum kv_status zms_kv_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    struct zms_kv *adapter = context;
    uint32_t id = 0U;
    if (adapter == NULL || !zms_kv_id(key, key_length_bytes, &id)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const ssize_t length = zms_get_data_length(&adapter->fs, id);
    if (length == -ENOENT) {
        return KV_STATUS_NOT_FOUND;
    }
    if (length < 0) {
        return KV_STATUS_IO_ERROR;
    }
    return zms_delete(&adapter->fs, id) == 0 ? KV_STATUS_OK : KV_STATUS_IO_ERROR;
}

static enum kv_status zms_kv_sync(void *context)
{
    return context == NULL ? KV_STATUS_INVALID_ARGUMENT : KV_STATUS_OK;
}

static enum kv_status zms_kv_reopen(void *context)
{
    struct zms_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    bool interrupted = false;
    if (fsim_device_is_interrupted(adapter->flash_device.flash, &interrupted) != FSIM_STATUS_OK ||
        (interrupted && fsim_device_reopen(adapter->flash_device.flash) != FSIM_STATUS_OK)) {
        return KV_STATUS_IO_ERROR;
    }
    return zms_kv_mount(adapter) == ZMS_KV_STATUS_OK ? KV_STATUS_OK : KV_STATUS_IO_ERROR;
}

/* zms_sector_use_next closes the active sector, moves to the next one and collects the sector after
 * it: a sector switch that collects. It erases on every call, so it wears the flash. */
static enum kv_status zms_kv_collect(void *context)
{
    struct zms_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return zms_sector_use_next(&adapter->fs) == 0 ? KV_STATUS_OK : KV_STATUS_IO_ERROR;
}

static const struct kv_maintenance zms_kv_maintenance = {.collect = zms_kv_collect};

struct kv_store zms_kv_as_store(struct zms_kv *adapter)
{
    return (struct kv_store){
        .context = adapter,
        .put = zms_kv_put,
        .get = zms_kv_get,
        .remove = zms_kv_remove,
        .sync = zms_kv_sync,
        .reopen = zms_kv_reopen,
        .maintenance = &zms_kv_maintenance,
    };
}
