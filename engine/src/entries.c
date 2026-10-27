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

size_t entries_find(const struct fkv_entry_table *table, const uint8_t *key, size_t key_length,
                    bool *found_out)
{
    size_t position = 0U;

    while (position < table->entry_count &&
           entries_compare_keys(table->entries[position].key, table->entries[position].key_length,
                                key, key_length) < 0) {
        ++position;
    }
    *found_out = position < table->entry_count &&
                 entries_compare_keys(table->entries[position].key,
                                      table->entries[position].key_length, key, key_length) == 0;
    return position;
}

bool entries_key_is_valid(const uint8_t *key, size_t key_length)
{
    return key != NULL && key_length > 0U && key_length <= FKV_MAX_KEY_BYTES;
}

enum fkv_status entries_get(const struct fkv_entry_table *table, const uint8_t *key,
                            size_t key_length, uint8_t *value, size_t capacity, size_t *length_out)
{
    bool found = false;
    size_t position = entries_find(table, key, key_length, &found);

    if (!found) {
        return FKV_NOT_FOUND;
    }
    *length_out = table->entries[position].value_length;
    if (capacity < *length_out) {
        return FKV_BUFFER_TOO_SMALL;
    }
    if (*length_out > 0U) {
        fkv_copy_bytes(value, table->entries[position].value, *length_out);
    }
    return FKV_OK;
}

bool entries_snapshot_is_valid(const struct fkv_snapshot *snapshot)
{
    return snapshot != NULL && snapshot->table.entry_count <= FKV_MAX_KEYS;
}

void entries_copy(struct fkv_entry_table *target, const struct fkv_entry_table *source)
{
    for (size_t index = 0U; index < source->entry_count; ++index) {
        target->entries[index] = source->entries[index];
    }
    target->entry_count = source->entry_count;
}

bool entries_contains(const struct fkv_entry_table *table, const uint8_t *key, size_t key_length)
{
    for (size_t position = 0U; position < table->entry_count; ++position) {
        if (entries_compare_keys(table->entries[position].key, table->entries[position].key_length,
                                 key, key_length) == 0) {
            return true;
        }
    }
    return false;
}

/* Shifts the entries from position on up by one place. */
static void make_room(struct fkv_entry_table *table, size_t position)
{
    for (size_t index = table->entry_count; index > position; --index) {
        table->entries[index] = table->entries[index - 1U];
    }
    table->entry_count += 1U;
}

void entries_remove_at(struct fkv_entry_table *table, size_t position)
{
    for (size_t index = position; index + 1U < table->entry_count; ++index) {
        table->entries[index] = table->entries[index + 1U];
    }
    table->entry_count -= 1U;
}

void entries_put(struct fkv_entry_table *table, const uint8_t *key, size_t key_length,
                 const uint8_t *value, size_t value_length)
{
    bool found = false;
    size_t position = entries_find(table, key, key_length, &found);
    struct fkv_entry *entry;

    if (!found) {
        make_room(table, position);
        table->entries[position].key_length = (uint8_t)key_length;
        fkv_copy_bytes(table->entries[position].key, key, key_length);
    }
    entry = &table->entries[position];
    entry->value_length = (uint16_t)value_length;
    if (value_length > 0U) {
        fkv_copy_bytes(entry->value, value, value_length);
    }
}

void entries_remove(struct fkv_entry_table *table, const uint8_t *key, size_t key_length)
{
    bool found = false;
    size_t position = entries_find(table, key, key_length, &found);

    if (found) {
        entries_remove_at(table, position);
    }
}

/* Removes every entry of the table. */
void entries_clear(struct fkv_entry_table *table)
{
    table->entry_count = 0U;
}
