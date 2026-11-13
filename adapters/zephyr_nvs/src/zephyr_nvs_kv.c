#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kvss/nvs.h>
#include <zephyr_nvs_kv/zephyr_nvs_kv.h>

/* NVS reserves this id for its sector-close and garbage-collection entries. */
#define ZEPHYR_NVS_KV_RESERVED_ID   0xFFFFU
#define ZEPHYR_NVS_KV_BITS_PER_BYTE 8U
/* An entry of NVS is 8 bytes, rounded up to the write block when that block is larger than 8 bytes
 * (subsys/kvss/nvs/nvs.c, nvs_al_size). */
#define ZEPHYR_NVS_KV_ATE_BYTES 8U

struct zephyr_nvs_kv {
    struct device flash_device;
    struct nvs_fs fs;
    uint8_t value[ZEPHYR_NVS_KV_MAX_VALUE_BYTES];
};

enum zephyr_nvs_kv_status zephyr_nvs_kv_create(struct fsim_device *device,
                                               struct zephyr_nvs_kv **adapter_out)
{
    if (adapter_out == NULL) {
        return ZEPHYR_NVS_KV_STATUS_INVALID_ARGUMENT;
    }
    *adapter_out = NULL;
    struct device flash_device = {NULL, 0U, 0U, {0U, 0U}};
    const enum zephyr_nvs_kv_status status = zephyr_nvs_flash_device_init(device, &flash_device);
    if (status != ZEPHYR_NVS_KV_STATUS_OK) {
        return status;
    }
    if (flash_device.sector_size_bytes > UINT32_MAX || flash_device.sector_count > UINT16_MAX) {
        return ZEPHYR_NVS_KV_STATUS_INVALID_ARGUMENT;
    }
    struct zephyr_nvs_kv *adapter = calloc(1U, sizeof(*adapter));
    if (adapter == NULL) {
        return ZEPHYR_NVS_KV_STATUS_NO_MEMORY;
    }
    adapter->flash_device = flash_device;
    *adapter_out = adapter;
    return ZEPHYR_NVS_KV_STATUS_OK;
}

enum zephyr_nvs_kv_status zephyr_nvs_kv_mount(struct zephyr_nvs_kv *adapter)
{
    if (adapter == NULL) {
        return ZEPHYR_NVS_KV_STATUS_INVALID_ARGUMENT;
    }
    adapter->fs.offset = 0;
    adapter->fs.flash_device = &adapter->flash_device;
#ifdef ZEPHYR_NVS_SECTOR_FIELDS_16_BIT
    if (adapter->flash_device.sector_size_bytes > UINT16_MAX) {
        return ZEPHYR_NVS_KV_STATUS_INVALID_ARGUMENT;
    }
    adapter->fs.sector_size = (uint16_t)adapter->flash_device.sector_size_bytes;
#else
    adapter->fs.sector_size = (uint32_t)adapter->flash_device.sector_size_bytes;
#endif
    adapter->fs.sector_count = (uint16_t)adapter->flash_device.sector_count;
    return nvs_mount(&adapter->fs) == 0 ? ZEPHYR_NVS_KV_STATUS_OK
                                        : ZEPHYR_NVS_KV_STATUS_LIBRARY_ERROR;
}

enum zephyr_nvs_kv_status zephyr_nvs_kv_format(struct zephyr_nvs_kv *adapter)
{
    if (adapter == NULL) {
        return ZEPHYR_NVS_KV_STATUS_INVALID_ARGUMENT;
    }
    for (size_t sector = 0U; sector < adapter->flash_device.sector_count; ++sector) {
        if (fsim_erase_sector(adapter->flash_device.flash, sector) != FSIM_STATUS_OK) {
            return ZEPHYR_NVS_KV_STATUS_LIBRARY_ERROR;
        }
    }
    return zephyr_nvs_kv_mount(adapter);
}

void zephyr_nvs_kv_destroy(struct zephyr_nvs_kv *adapter)
{
    free(adapter);
}

/* Reads a key as its NVS id. Returns false for a key of another length or one that names the
 * reserved id or a larger number. */
static bool zephyr_nvs_kv_id(const uint8_t *key, size_t key_length, uint16_t *id_out)
{
    if (key == NULL || key_length != ZEPHYR_NVS_KV_KEY_BYTES) {
        return false;
    }
    uint32_t number = 0U;
    for (size_t index = key_length; index > 0U; --index) {
        number = (number << ZEPHYR_NVS_KV_BITS_PER_BYTE) | key[index - 1U];
    }
    if (number >= ZEPHYR_NVS_KV_RESERVED_ID) {
        return false;
    }
    *id_out = (uint16_t)number;
    return true;
}

static enum kv_status zephyr_nvs_kv_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                        const uint8_t *value, size_t value_length_bytes)
{
    struct zephyr_nvs_kv *adapter = context;
    uint16_t id = 0U;
    if (adapter == NULL || value == NULL || value_length_bytes == 0U ||
        value_length_bytes > ZEPHYR_NVS_KV_MAX_VALUE_BYTES ||
        !zephyr_nvs_kv_id(key, key_length_bytes, &id)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    const ssize_t written = nvs_write(&adapter->fs, id, value, value_length_bytes);
    if (written >= 0) {
        return KV_STATUS_OK;
    }
    return written == -ENOSPC ? KV_STATUS_NO_SPACE : KV_STATUS_IO_ERROR;
}

/* Returns the longest read that NVS accepts on this layout: the sector size less the two entries
 * that nvs_read_hist keeps free, or the value buffer when that is shorter. */
static size_t zephyr_nvs_kv_read_limit_bytes(const struct zephyr_nvs_kv *adapter)
{
    const size_t write_block_bytes = flash_get_write_block_size(&adapter->flash_device);
    const size_t ate_bytes =
        write_block_bytes > ZEPHYR_NVS_KV_ATE_BYTES ? write_block_bytes : ZEPHYR_NVS_KV_ATE_BYTES;
    const size_t layout_bytes = adapter->fs.sector_size - (2U * ate_bytes);
    return layout_bytes < sizeof(adapter->value) ? layout_bytes : sizeof(adapter->value);
}

/* Reads the value of `id` into the adapter's buffer and sets `length_out` to its length. */
static enum kv_status zephyr_nvs_kv_read(struct zephyr_nvs_kv *adapter, uint16_t id,
                                         size_t *length_out)
{
    const ssize_t length =
        nvs_read(&adapter->fs, id, adapter->value, zephyr_nvs_kv_read_limit_bytes(adapter));
    if (length == -ENOENT) {
        return KV_STATUS_NOT_FOUND;
    }
    if (length < 0 || (size_t)length > sizeof(adapter->value)) {
        return KV_STATUS_IO_ERROR;
    }
    *length_out = (size_t)length;
    return KV_STATUS_OK;
}

static enum kv_status zephyr_nvs_kv_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                        uint8_t *value, size_t value_capacity_bytes,
                                        size_t *value_length_out)
{
    struct zephyr_nvs_kv *adapter = context;
    uint16_t id = 0U;
    if (adapter == NULL || value_length_out == NULL ||
        (value == NULL && value_capacity_bytes > 0U) ||
        !zephyr_nvs_kv_id(key, key_length_bytes, &id)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    size_t length = 0U;
    const enum kv_status status = zephyr_nvs_kv_read(adapter, id, &length);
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

static enum kv_status zephyr_nvs_kv_remove(void *context, const uint8_t *key,
                                           size_t key_length_bytes)
{
    struct zephyr_nvs_kv *adapter = context;
    uint16_t id = 0U;
    if (adapter == NULL || !zephyr_nvs_kv_id(key, key_length_bytes, &id)) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    size_t length = 0U;
    const enum kv_status status = zephyr_nvs_kv_read(adapter, id, &length);
    if (status != KV_STATUS_OK) {
        return status;
    }
    return nvs_delete(&adapter->fs, id) == 0 ? KV_STATUS_OK : KV_STATUS_IO_ERROR;
}

static enum kv_status zephyr_nvs_kv_sync(void *context)
{
    return context == NULL ? KV_STATUS_INVALID_ARGUMENT : KV_STATUS_OK;
}

static enum kv_status zephyr_nvs_kv_reopen(void *context)
{
    struct zephyr_nvs_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    bool interrupted = false;
    if (fsim_device_is_interrupted(adapter->flash_device.flash, &interrupted) != FSIM_STATUS_OK ||
        (interrupted && fsim_device_reopen(adapter->flash_device.flash) != FSIM_STATUS_OK)) {
        return KV_STATUS_IO_ERROR;
    }
    return zephyr_nvs_kv_mount(adapter) == ZEPHYR_NVS_KV_STATUS_OK ? KV_STATUS_OK
                                                                   : KV_STATUS_IO_ERROR;
}

struct kv_store zephyr_nvs_kv_as_store(struct zephyr_nvs_kv *adapter)
{
    return (struct kv_store){
        .context = adapter,
        .put = zephyr_nvs_kv_put,
        .get = zephyr_nvs_kv_get,
        .remove = zephyr_nvs_kv_remove,
        .sync = zephyr_nvs_kv_sync,
        .reopen = zephyr_nvs_kv_reopen,
    };
}
