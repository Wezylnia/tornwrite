#include <stddef.h>

#include "codec.h"
#include "entries.h"
#include "flashkv/flashkv.h"
#include "store_lock.h"

/* Iteration over the live keys in RAM, or over the keys of a snapshot. The iterator holds the key
 * it starts from and whether that key was returned already; each step finds the first entry at or
 * after it, so a write between two steps moves no position that the iterator holds. Each call over
 * a store holds the store's lock while it reads the store; a call over a snapshot takes no lock. */

static enum fkv_status check_store(const struct fkv_store *store)
{
    if (store == NULL) {
        return FKV_INVALID_ARGUMENT;
    }
    return store->open ? FKV_OK : FKV_NOT_OPEN;
}

/* Reports whether a bound is at most FKV_MAX_KEY_BYTES long and has bytes when it is not empty. */
static bool bound_is_valid(const uint8_t *bytes, size_t length_bytes)
{
    return length_bytes <= FKV_MAX_KEY_BYTES && (bytes != NULL || length_bytes == 0U);
}

/* Fills iterator so that its first step returns the first key of table at or after from that lies
 * within bound. store is the store of the table, or NULL for a snapshot. */
static void start_iteration(struct fkv_iterator *iterator, const struct fkv_store *store,
                            const struct fkv_entry_table *table, bool by_prefix,
                            const uint8_t *from, size_t from_length, const uint8_t *bound,
                            size_t bound_length)
{
    iterator->store = store;
    iterator->table = table;
    iterator->by_prefix = by_prefix;
    iterator->bound_length = (uint8_t)bound_length;
    if (bound_length > 0U) {
        fkv_copy_bytes(iterator->bound, bound, bound_length);
    }
    iterator->after_from = false;
    iterator->from_length = (uint8_t)from_length;
    if (from_length > 0U) {
        fkv_copy_bytes(iterator->from, from, from_length);
    }
}

enum fkv_status fkv_iterator_begin_prefix(const struct fkv_store *store, const uint8_t *prefix,
                                          size_t prefix_length, struct fkv_iterator *iterator)
{
    enum fkv_status status;

    if (iterator == NULL || !bound_is_valid(prefix, prefix_length) || store == NULL) {
        return FKV_INVALID_ARGUMENT;
    }
    store_lock_acquire(store);
    status = check_store(store);
    store_lock_release(store);
    if (status == FKV_OK) {
        start_iteration(iterator, store, &store->table, true, prefix, prefix_length, prefix,
                        prefix_length);
    }
    return status;
}

enum fkv_status fkv_iterator_begin_range(const struct fkv_store *store, const uint8_t *start,
                                         size_t start_length, const uint8_t *end, size_t end_length,
                                         struct fkv_iterator *iterator)
{
    enum fkv_status status;

    if (iterator == NULL || !bound_is_valid(start, start_length) ||
        !bound_is_valid(end, end_length) || store == NULL) {
        return FKV_INVALID_ARGUMENT;
    }
    store_lock_acquire(store);
    status = check_store(store);
    store_lock_release(store);
    if (status == FKV_OK) {
        start_iteration(iterator, store, &store->table, false, start, start_length, end,
                        end_length);
    }
    return status;
}

enum fkv_status fkv_snapshot_iterator_begin_prefix(const struct fkv_snapshot *snapshot,
                                                   const uint8_t *prefix, size_t prefix_length,
                                                   struct fkv_iterator *iterator)
{
    if (iterator == NULL || !bound_is_valid(prefix, prefix_length) ||
        !entries_snapshot_is_valid(snapshot)) {
        return FKV_INVALID_ARGUMENT;
    }
    start_iteration(iterator, NULL, &snapshot->table, true, prefix, prefix_length, prefix,
                    prefix_length);
    return FKV_OK;
}

enum fkv_status fkv_snapshot_iterator_begin_range(const struct fkv_snapshot *snapshot,
                                                  const uint8_t *start, size_t start_length,
                                                  const uint8_t *end, size_t end_length,
                                                  struct fkv_iterator *iterator)
{
    if (iterator == NULL || !bound_is_valid(start, start_length) ||
        !bound_is_valid(end, end_length) || !entries_snapshot_is_valid(snapshot)) {
        return FKV_INVALID_ARGUMENT;
    }
    start_iteration(iterator, NULL, &snapshot->table, false, start, start_length, end, end_length);
    return FKV_OK;
}

/* Reports whether entry lies within the bound: it begins with the prefix, or it sorts before the
 * end of a range whose end is not open. */
static bool within_bound(const struct fkv_iterator *iterator, const struct fkv_entry *entry)
{
    if (iterator->by_prefix) {
        return entry->key_length >= iterator->bound_length &&
               entries_compare_keys(entry->key, iterator->bound_length, iterator->bound,
                                    iterator->bound_length) == 0;
    }
    return iterator->bound_length == 0U ||
           entries_compare_keys(entry->key, entry->key_length, iterator->bound,
                                iterator->bound_length) < 0;
}

/* Returns the entry that the next step returns, or NULL when none lies within the bound. */
static const struct fkv_entry *next_entry(const struct fkv_iterator *iterator)
{
    const struct fkv_entry_table *table = iterator->table;
    bool found = false;
    size_t position = entries_find(table, iterator->from, iterator->from_length, &found);

    if (found && iterator->after_from) {
        position += 1U;
    }
    if (position == table->entry_count || !within_bound(iterator, &table->entries[position])) {
        return NULL;
    }
    return &table->entries[position];
}

static enum fkv_status check_next_arguments(const struct fkv_iterator *iterator, const uint8_t *key,
                                            size_t key_capacity, const size_t *key_length_out,
                                            const uint8_t *value, size_t value_capacity,
                                            const size_t *value_length_out)
{
    if (iterator == NULL || key_length_out == NULL || value_length_out == NULL ||
        (key == NULL && key_capacity > 0U) || (value == NULL && value_capacity > 0U)) {
        return FKV_INVALID_ARGUMENT;
    }
    return iterator->table == NULL ? FKV_INVALID_ARGUMENT : FKV_OK;
}

/* The step of fkv_iterator_next over the entries of the iterator. */
static enum fkv_status step(struct fkv_iterator *iterator, uint8_t *key, size_t key_capacity,
                            size_t *key_length_out, uint8_t *value, size_t value_capacity,
                            size_t *value_length_out)
{
    const struct fkv_entry *entry = next_entry(iterator);

    if (entry == NULL) {
        return FKV_NOT_FOUND;
    }
    *key_length_out = entry->key_length;
    *value_length_out = entry->value_length;
    if (key_capacity < entry->key_length || value_capacity < entry->value_length) {
        return FKV_BUFFER_TOO_SMALL;
    }
    fkv_copy_bytes(key, entry->key, entry->key_length);
    if (entry->value_length > 0U) {
        fkv_copy_bytes(value, entry->value, entry->value_length);
    }
    fkv_copy_bytes(iterator->from, entry->key, entry->key_length);
    iterator->from_length = entry->key_length;
    iterator->after_from = true;
    return FKV_OK;
}

enum fkv_status fkv_iterator_next(struct fkv_iterator *iterator, uint8_t *key, size_t key_capacity,
                                  size_t *key_length_out, uint8_t *value, size_t value_capacity,
                                  size_t *value_length_out)
{
    enum fkv_status status = check_next_arguments(iterator, key, key_capacity, key_length_out,
                                                  value, value_capacity, value_length_out);

    if (status != FKV_OK) {
        return status;
    }
    if (iterator->store == NULL) {
        return step(iterator, key, key_capacity, key_length_out, value, value_capacity,
                    value_length_out);
    }
    store_lock_acquire(iterator->store);
    status = check_store(iterator->store);
    if (status == FKV_OK) {
        status = step(iterator, key, key_capacity, key_length_out, value, value_capacity,
                      value_length_out);
    }
    store_lock_release(iterator->store);
    return status;
}
