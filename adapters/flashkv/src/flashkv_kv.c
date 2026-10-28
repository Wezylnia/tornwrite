#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_kv.h>

struct flashkv_kv {
    struct fsim_device *device;
    struct fkv_flash_port port;
    struct fkv_store store;
    struct fkv_snapshot snapshot;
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

/* A call in the wrong transaction state is an invalid argument; every other status maps as in the
 * calls that act on one key. */
static enum kv_status flashkv_kv_status_from_transaction(enum fkv_status status)
{
    return status == FKV_TRANSACTION_STATE ? KV_STATUS_INVALID_ARGUMENT
                                           : flashkv_kv_status_from_engine(status);
}

/* The held snapshot is RAM that a new open of the store does not keep. */
static void flashkv_kv_discard_snapshot(struct flashkv_kv *adapter)
{
    memset(&adapter->snapshot, 0, sizeof(adapter->snapshot));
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
    flashkv_kv_discard_snapshot(adapter);
    return fkv_format(&adapter->store, &adapter->port) == FKV_OK ? FLASHKV_KV_STATUS_OK
                                                                 : FLASHKV_KV_STATUS_ENGINE_ERROR;
}

enum flashkv_kv_status flashkv_kv_mount(struct flashkv_kv *adapter)
{
    if (adapter == NULL) {
        return FLASHKV_KV_STATUS_INVALID_ARGUMENT;
    }
    flashkv_kv_discard_snapshot(adapter);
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
    flashkv_kv_discard_snapshot(adapter);
    if (fsim_device_is_interrupted(adapter->device, &interrupted) != FSIM_STATUS_OK ||
        (interrupted && fsim_device_reopen(adapter->device) != FSIM_STATUS_OK)) {
        return KV_STATUS_IO_ERROR;
    }
    return flashkv_kv_status_from_engine(fkv_open(&adapter->store, &adapter->port));
}

static enum kv_status flashkv_kv_transaction_begin(void *context)
{
    struct flashkv_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return flashkv_kv_status_from_transaction(fkv_transaction_begin(&adapter->store));
}

static enum kv_status flashkv_kv_transaction_put(void *context, const uint8_t *key,
                                                 size_t key_length_bytes, const uint8_t *value,
                                                 size_t value_length_bytes)
{
    struct flashkv_kv *adapter = context;
    if (adapter == NULL || value_length_bytes == 0U) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return flashkv_kv_status_from_transaction(
        fkv_transaction_put(&adapter->store, key, key_length_bytes, value, value_length_bytes));
}

static enum kv_status flashkv_kv_transaction_remove(void *context, const uint8_t *key,
                                                    size_t key_length_bytes)
{
    struct flashkv_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return flashkv_kv_status_from_transaction(
        fkv_transaction_delete(&adapter->store, key, key_length_bytes));
}

static enum kv_status flashkv_kv_transaction_commit(void *context)
{
    struct flashkv_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return flashkv_kv_status_from_transaction(fkv_transaction_commit(&adapter->store));
}

static enum kv_status flashkv_kv_transaction_abort(void *context)
{
    struct flashkv_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return flashkv_kv_status_from_transaction(fkv_transaction_abort(&adapter->store));
}

static enum kv_status flashkv_kv_snapshot_take(void *context)
{
    struct flashkv_kv *adapter = context;
    if (adapter == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    return flashkv_kv_status_from_engine(fkv_snapshot_take(&adapter->store, &adapter->snapshot));
}

/* The length is reported only on success, so a failed read leaves every output unchanged. */
static enum kv_status flashkv_kv_snapshot_get(void *context, const uint8_t *key,
                                              size_t key_length_bytes, uint8_t *value,
                                              size_t value_capacity_bytes, size_t *value_length_out)
{
    const struct flashkv_kv *adapter = context;
    if (adapter == NULL || value_length_out == NULL) {
        return KV_STATUS_INVALID_ARGUMENT;
    }
    size_t length = 0U;
    const enum fkv_status status = fkv_snapshot_get(&adapter->snapshot, key, key_length_bytes,
                                                    value, value_capacity_bytes, &length);
    if (status == FKV_OK) {
        *value_length_out = length;
    }
    return flashkv_kv_status_from_engine(status);
}

/* The engine has no explicit collection: its compaction runs inside a write. */
static const struct kv_maintenance flashkv_kv_maintenance = {
    .collect = NULL,
    .transaction_begin = flashkv_kv_transaction_begin,
    .transaction_put = flashkv_kv_transaction_put,
    .transaction_remove = flashkv_kv_transaction_remove,
    .transaction_commit = flashkv_kv_transaction_commit,
    .transaction_abort = flashkv_kv_transaction_abort,
    .snapshot_take = flashkv_kv_snapshot_take,
    .snapshot_get = flashkv_kv_snapshot_get,
};

struct kv_store flashkv_kv_as_store(struct flashkv_kv *adapter)
{
    return (struct kv_store){
        .context = adapter,
        .put = flashkv_kv_put,
        .get = flashkv_kv_get,
        .remove = flashkv_kv_remove,
        .sync = flashkv_kv_sync,
        .reopen = flashkv_kv_reopen,
        .maintenance = &flashkv_kv_maintenance,
    };
}
