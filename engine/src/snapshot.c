#include <stddef.h>

#include "entries.h"
#include "flashkv/flashkv.h"
#include "store_lock.h"

/* Snapshots: copies of the entries of a store, which a reader searches and walks without the
 * store's lock. */

enum fkv_status fkv_snapshot_take(const struct fkv_store *store, struct fkv_snapshot *snapshot_out)
{
    enum fkv_status status = FKV_NOT_OPEN;

    if (store == NULL || snapshot_out == NULL) {
        return FKV_INVALID_ARGUMENT;
    }
    store_lock_acquire(store);
    if (store->open) {
        entries_copy(&snapshot_out->table, &store->table);
        status = FKV_OK;
    }
    store_lock_release(store);
    return status;
}

enum fkv_status fkv_snapshot_get(const struct fkv_snapshot *snapshot, const uint8_t *key,
                                 size_t key_length, uint8_t *value, size_t capacity,
                                 size_t *length_out)
{
    if (!entries_snapshot_is_valid(snapshot) || !entries_key_is_valid(key, key_length) ||
        length_out == NULL || (value == NULL && capacity > 0U)) {
        return FKV_INVALID_ARGUMENT;
    }
    return entries_get(&snapshot->table, key, key_length, value, capacity, length_out);
}
