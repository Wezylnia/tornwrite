#include <stdbool.h>
#include <stdlib.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_kv.h>

struct flashkv_kv {
    struct fsim_device *device;
    struct fkv_flash_port port;
    struct fkv_store store;
};

static enum kv_status flashkv_kv_status_from_engine(enum fkv_status status)
{
    switch (status) {
    case FKV_OK:
        return KV_STATUS_OK;
    case FKV_INVALID_ARGUMENT:
        return KV_STATUS_INVALID_ARGUMENT;
    case FKV_NOT_FOUND:
        return KV_STATUS_NOT_FOUND;
    case FKV_BUFFER_TOO_SMALL:
        return KV_STATUS_BUFFER_TOO_SMALL;
    case FKV_CAPACITY:
    case FKV_NO_SPACE:
        return KV_STATUS_NO_SPACE;
    case FKV_FLASH_ERROR:
    case FKV_NOT_OPEN:
    case FKV_TRANSACTION_STATE:
    default:
        return KV_STATUS_IO_ERROR;
    }
}

enum flashkv_kv_status flashkv_kv_create(struct fsim_device *device,
                                         struct flashkv_kv **adapter_out)
{
    if (adapter_out == NULL) {
        return FLASHKV_KV_STATUS_INVALID_ARGUMENT;
    }
    *adapter_out = NULL;
    struct fkv_flash_port port = {0};
    const enum flashkv_kv_status port_status = flashkv_port_from_device(device, &port);
    if (port_status != FLASHKV_KV_STATUS_OK) {
        return port_status;
    }
    struct flashkv_kv *adapter = calloc(1U, sizeof(*adapter));
    if (adapter == NULL) {
        return FLASHKV_KV_STATUS_NO_MEMORY;
    }
    adapter->device = device;
    adapter->port = port;
    *adapter_out = adapter;
    return FLASHKV_KV_STATUS_OK;
}

enum flashkv_kv_status flashkv_kv_format(struct flashkv_kv *adapter)
{
    if (adapter == NULL) {
        return FLASHKV_KV_STATUS_INVALID_ARGUMENT;
    }
    return fkv_format(&adapter->store, &adapter->port) == FKV_OK ? FLASHKV_KV_STATUS_OK
                                                                 : FLASHKV_KV_STATUS_ENGINE_ERROR;
}

enum flashkv_kv_status flashkv_kv_mount(struct flashkv_kv *adapter)
{
    if (adapter == NULL) {
        return FLASHKV_KV_STATUS_INVALID_ARGUMENT;
    }
    return fkv_open(&adapter->store, &adapter->port) == FKV_OK ? FLASHKV_KV_STATUS_OK
                                                               : FLASHKV_KV_STATUS_ENGINE_ERROR;
}

void flashkv_kv_destroy(struct flashkv_kv *adapter)
{
    free(adapter);
}

static enum kv_status flashkv_kv_put(void *context, const uint8_t *key, size_t key_length_bytes,
                                     const uint8_t *value, size_t value_length_bytes)
{
    struct flashkv_kv *adapter = context;
    if (adapter == NULL || value_length_bytes == 0U) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return flashkv_kv_status_from_engine(
        fkv_put(&adapter->store, key, key_length_bytes, value, value_length_bytes));
}

/* The length is reported only on success, so a failed get leaves every output unchanged. */
static enum kv_status flashkv_kv_get(void *context, const uint8_t *key, size_t key_length_bytes,
                                     uint8_t *value, size_t value_capacity_bytes,
                                     size_t *value_length_out)
{
    const struct flashkv_kv *adapter = context;
    if (adapter == NULL || value_length_out == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    size_t length = 0U;
    const enum fkv_status status =
        fkv_get(&adapter->store, key, key_length_bytes, value, value_capacity_bytes, &length);
    if (status == FKV_OK) {
        *value_length_out = length;
    }
    return flashkv_kv_status_from_engine(status);
}

static enum kv_status flashkv_kv_remove(void *context, const uint8_t *key, size_t key_length_bytes)
{
    struct flashkv_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return flashkv_kv_status_from_engine(fkv_delete(&adapter->store, key, key_length_bytes));
}

static enum kv_status flashkv_kv_sync(void *context)
{
    return context == NULL ? KV_STATUS_INVALID_ARGUMENT : KV_STATUS_OK;
}

static enum kv_status flashkv_kv_reopen(void *context)
{
    struct flashkv_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    bool interrupted = false;
    if (fsim_device_is_interrupted(adapter->device, &interrupted) != FSIM_STATUS_OK ||
        (interrupted && fsim_device_reopen(adapter->device) != FSIM_STATUS_OK)) {
        return KV_STATUS_IO_ERROR;
    }
    return flashkv_kv_status_from_engine(fkv_open(&adapter->store, &adapter->port));
}

struct kv_store flashkv_kv_as_store(struct flashkv_kv *adapter)
{
    return (struct kv_store){
        .context = adapter,
        .put = flashkv_kv_put,
        .get = flashkv_kv_get,
        .remove = flashkv_kv_remove,
        .sync = flashkv_kv_sync,
        .reopen = flashkv_kv_reopen,
    };
}
