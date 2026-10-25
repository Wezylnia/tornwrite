#include "entries.h"

#include "codec.h"

int entries_compare_keys(const uint8_t *left, size_t left_length, const uint8_t *right,
                         size_t right_length)
{
    size_t common = left_length < right_length ? left_length : right_length;

    for (size_t index = 0U; index < common; ++index) {
        if (left[index] != right[index]) {
            return left[index] < right[index] ? -1 : 1;
        }
    }
    if (left_length == right_length) {
        return 0;
    }
    return left_length < right_length ? -1 : 1;
}

size_t entries_find(const struct fkv_store *store, const uint8_t *key, size_t key_length,
                    bool *found_out)
{
    size_t position = 0U;

    while (position < store->entry_count &&
           entries_compare_keys(store->entries[position].key, store->entries[position].key_length,
                                key, key_length) < 0) {
        ++position;
    }
    *found_out = position < store->entry_count &&
                 entries_compare_keys(store->entries[position].key,
                                      store->entries[position].key_length, key, key_length) == 0;
    return position;
}

bool entries_contains(const struct fkv_store *store, const uint8_t *key, size_t key_length)
{
    for (size_t position = 0U; position < store->entry_count; ++position) {
        if (entries_compare_keys(store->entries[position].key, store->entries[position].key_length,
                                 key, key_length) == 0) {
            return true;
        }
    }
    return false;
}

/* Shifts the entries from position on up by one place. */
static void make_room(struct fkv_store *store, size_t position)
{
    for (size_t index = store->entry_count; index > position; --index) {
        store->entries[index] = store->entries[index - 1U];
    }
    store->entry_count += 1U;
}

void entries_remove_at(struct fkv_store *store, size_t position)
{
    for (size_t index = position; index + 1U < store->entry_count; ++index) {
        store->entries[index] = store->entries[index + 1U];
    }
    store->entry_count -= 1U;
}

void entries_put(struct fkv_store *store, const uint8_t *key, size_t key_length,
                 const uint8_t *value, size_t value_length)
{
    bool found = false;
    size_t position = entries_find(store, key, key_length, &found);
    struct fkv_entry *entry;

    if (!found) {
        make_room(store, position);
        store->entries[position].key_length = (uint8_t)key_length;
        fkv_copy_bytes(store->entries[position].key, key, key_length);
    }
    entry = &store->entries[position];
    entry->value_length = (uint16_t)value_length;
    if (value_length > 0U) {
        fkv_copy_bytes(entry->value, value, value_length);
    }
}

void entries_remove(struct fkv_store *store, const uint8_t *key, size_t key_length)
{
    bool found = false;
    size_t position = entries_find(store, key, key_length, &found);

    if (found) {
        entries_remove_at(store, position);
    }
}

/* Removes every entry of the table. */
void entries_clear(struct fkv_store *store)
{
    store->entry_count = 0U;
}
