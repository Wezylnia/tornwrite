#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "anchor_log.h"
#include "codec.h"
#include "entries.h"
#include "flashkv/flashkv.h"
#include "format.h"
#include "recovery.h"
#include "sector_allocation.h"
#include "sector_table.h"
#include "store_lock.h"
#include "store_log.h"
#include "worst_case_cost.h"

static bool program_unit_is_supported(size_t program_unit_bytes)
{
    return program_unit_bytes == 1U || program_unit_bytes == 2U || program_unit_bytes == 4U ||
           program_unit_bytes == 8U || program_unit_bytes == 16U || program_unit_bytes == 32U;
}

static bool port_is_complete(const struct fkv_flash_port *port)
{
    return port->read != NULL && port->program != NULL && port->erase != NULL;
}

/* Refuses a port whose device size, the sector count times the sector size, does not fit in size_t.
 * The sector count is checked first, so the division does not divide by zero. A chain limit below
 * the reserve is refused, so that an open after a cut right after a compaction finds room for the
 * new chain, the older chain and one free sector. */
static enum fkv_status validate_port(const struct fkv_flash_port *port)
{
    if (!program_unit_is_supported(port->program_unit_bytes) || !port_is_complete(port) ||
        port->sector_size_bytes % port->program_unit_bytes != 0U || port->sector_count < 2U ||
        port->sector_count > FKV_MAX_SECTORS ||
        port->sector_size_bytes > SIZE_MAX / port->sector_count ||
        !sector_allocation_holds_the_largest_writes(port) ||
        sector_allocation_chain_limit(port) < sector_allocation_reserve(port)) {
        return FKV_INVALID_ARGUMENT;
    }
    return FKV_OK;
}

/* Marks the store closed under its lock first, so that a reader sees no entry while the rest of
 * the state is reset. */
static void reset_state(struct fkv_store *store)
{
    store_set_open(store, false);
    store->entry_count = 0U;
    store_log_clear_sector_marks(store);
    for (size_t sector = 0U; sector < FKV_MAX_SECTORS; ++sector) {
        store->sector_failed[sector] = false;
    }
    store->active_sector = 0U;
    store->active_offset_bytes = store->port.sector_size_bytes;
    /* The first allocation after a reset takes sector 0, the next in cyclic order. */
    store->last_allocated_sector = sector_allocation_data_sector_count(&store->port) - 1U;
    store->session_started = false;
    store->next_sequence = FKV_FIRST_NUMBER;
    store->next_transaction = FKV_FIRST_NUMBER;
    store->last_record_is_seal = false;
    store->transaction_open = false;
    store->operation_count = 0U;
    store->anchor_sector = 0U;
    store->anchor_slots_used = 0U;
    store->anchored_sequence = 0U;
    store->newest_anchor_in_active = false;
    store->snapshot_known = false;
    store->snapshot_sector = 0U;
    store->snapshot_sequence = 0U;
    store->active_sequence = 0U;
}

/* Checks the port, copies it and the lock into the store, and resets the state. A NULL lock leaves
 * the store without one. A refused port leaves the store unchanged. */
static enum fkv_status begin_store(struct fkv_store *store, const struct fkv_flash_port *port,
                                   const struct fkv_lock_port *lock)
{
    static const struct fkv_lock_port no_lock = {NULL, NULL, NULL};

    if (store == NULL || port == NULL || validate_port(port) != FKV_OK) {
        return FKV_INVALID_ARGUMENT;
    }
    store->port = *port;
    store->lock = lock != NULL ? *lock : no_lock;
    reset_state(store);
    return FKV_OK;
}

enum fkv_status fkv_worst_case_cost(const struct fkv_flash_port *port,
                                    struct fkv_worst_case *cost_out)
{
    if (port == NULL || cost_out == NULL || validate_port(port) != FKV_OK) {
        return FKV_INVALID_ARGUMENT;
    }
    worst_case_cost_compute(port, cost_out);
    return FKV_OK;
}

/* Reports whether two keys hold the same bytes. */
static bool keys_equal(const uint8_t *left, size_t left_length, const uint8_t *right,
                       size_t right_length)
{
    return left_length == right_length && memcmp(left, right, left_length) == 0;
}

static enum fkv_status check_open(const struct fkv_store *store)
{
    if (store == NULL) {
        return FKV_INVALID_ARGUMENT;
    }
    return store->open ? FKV_OK : FKV_NOT_OPEN;
}

/* Checks that the store is open and that the key has a valid length. */
static enum fkv_status check_key_access(const struct fkv_store *store, const uint8_t *key,
                                        size_t key_length)
{
    if (store == NULL) {
        return FKV_INVALID_ARGUMENT;
    }
    if (!store->open) {
        return FKV_NOT_OPEN;
    }
    if (key == NULL || key_length == 0U || key_length > FKV_MAX_KEY_BYTES) {
        return FKV_INVALID_ARGUMENT;
    }
    return FKV_OK;
}

/* Erases the anchor sectors first, so that a cut leaves no valid anchor and the open scans the data
 * sectors. Then erases the valid data sectors in ascending (sequence, index) order, then the other
 * data sectors in index order. A cut during the data erases leaves either the older state, whose
 * snapshot is still acknowledged, or no acknowledged snapshot, which opens as the empty store. */
static enum fkv_status erase_for_format(struct fkv_store *store, const struct sector_table *table)
{
    const size_t data_sectors = sector_allocation_data_sector_count(&store->port);
    enum fkv_status status = FKV_OK;

    for (size_t sector = data_sectors; status == FKV_OK && sector < store->port.sector_count;
         ++sector) {
        status = store_log_erase_sector(store, sector);
    }
    for (size_t position = 0U; status == FKV_OK && position < table->valid_count; ++position) {
        status = store_log_erase_sector(store, table->order[position]);
    }
    for (size_t sector = 0U; status == FKV_OK && sector < data_sectors; ++sector) {
        if (!table->valid[sector]) {
            status = store_log_erase_sector(store, sector);
        }
    }
    return status;
}

enum fkv_status fkv_format(struct fkv_store *store, const struct fkv_flash_port *port)
{
    struct sector_table table;
    enum fkv_status status = begin_store(store, port, NULL);

    if (status == FKV_OK) {
        status = sector_table_read(store, &table);
    }
    if (status == FKV_OK) {
        status = erase_for_format(store, &table);
    }
    if (status == FKV_OK) {
        status = anchor_log_append(store, 0U, 0U);
    }
    if (status == FKV_OK) {
        store_set_open(store, true);
    }
    return status;
}

/* Recovers the state, then writes and anchors a snapshot of it. The walk of the next open reaches
 * that snapshot from its own anchor. */
static enum fkv_status open_store(struct fkv_store *store, const struct fkv_flash_port *port,
                                  const struct fkv_lock_port *lock)
{
    enum fkv_status status = begin_store(store, port, lock);

    if (status == FKV_OK) {
        status = recovery_run(store);
    }
    if (status == FKV_OK) {
        status = store_log_write_snapshot(store);
    }
    if (status == FKV_OK) {
        store_set_open(store, true);
    }
    return status;
}

enum fkv_status fkv_open(struct fkv_store *store, const struct fkv_flash_port *port)
{
    return open_store(store, port, NULL);
}

enum fkv_status fkv_open_shared(struct fkv_store *store, const struct fkv_flash_port *port,
                                const struct fkv_lock_port *lock)
{
    if (lock == NULL || lock->acquire == NULL || lock->release == NULL) {
        return FKV_INVALID_ARGUMENT;
    }
    return open_store(store, port, lock);
}

/* The get of fkv_get, while the caller holds the store's lock. */
static enum fkv_status get_entry(const struct fkv_store *store, const uint8_t *key,
                                 size_t key_length, uint8_t *value, size_t capacity,
                                 size_t *length_out)
{
    enum fkv_status status = check_key_access(store, key, key_length);
    bool found = false;
    size_t position;

    if (status != FKV_OK) {
        return status;
    }
    if (length_out == NULL || (value == NULL && capacity > 0U)) {
        return FKV_INVALID_ARGUMENT;
    }
    position = entries_find(store, key, key_length, &found);
    if (!found) {
        return FKV_NOT_FOUND;
    }
    *length_out = store->entries[position].value_length;
    if (capacity < *length_out) {
        return FKV_BUFFER_TOO_SMALL;
    }
    if (*length_out > 0U) {
        fkv_copy_bytes(value, store->entries[position].value, *length_out);
    }
    return FKV_OK;
}

enum fkv_status fkv_get(const struct fkv_store *store, const uint8_t *key, size_t key_length,
                        uint8_t *value, size_t capacity, size_t *length_out)
{
    enum fkv_status status;

    if (store == NULL) {
        return FKV_INVALID_ARGUMENT;
    }
    store_lock_acquire(store);
    status = get_entry(store, key, key_length, value, capacity, length_out);
    store_lock_release(store);
    return status;
}

enum fkv_status fkv_put(struct fkv_store *store, const uint8_t *key, size_t key_length,
                        const uint8_t *value, size_t value_length)
{
    enum fkv_status status = check_key_access(store, key, key_length);
    struct fkv_record operation;

    if (status != FKV_OK) {
        return status;
    }
    if (store->transaction_open) {
        return FKV_TRANSACTION_STATE;
    }
    if (value_length > FKV_MAX_VALUE_BYTES || (value == NULL && value_length > 0U)) {
        return FKV_INVALID_ARGUMENT;
    }
    if (!entries_contains(store, key, key_length) && store->entry_count == FKV_MAX_KEYS) {
        return FKV_CAPACITY;
    }
    operation = (struct fkv_record){.type = FKV_RECORD_PUT,
                                    .key_length = (uint8_t)key_length,
                                    .value_length = (uint16_t)value_length,
                                    .key = key,
                                    .value = value};
    status = store_log_write_transaction(store, &operation, 1U);
    if (status == FKV_OK) {
        store_lock_acquire(store);
        entries_put(store, operation.key, operation.key_length, operation.value,
                    operation.value_length);
        store_lock_release(store);
    }
    return status;
}

enum fkv_status fkv_delete(struct fkv_store *store, const uint8_t *key, size_t key_length)
{
    enum fkv_status status = check_key_access(store, key, key_length);
    bool found = false;
    size_t position;
    struct fkv_record operation;

    if (status != FKV_OK) {
        return status;
    }
    if (store->transaction_open) {
        return FKV_TRANSACTION_STATE;
    }
    position = entries_find(store, key, key_length, &found);
    if (!found) {
        return FKV_NOT_FOUND;
    }
    operation = (struct fkv_record){
        .type = FKV_RECORD_DELETE, .key_length = (uint8_t)key_length, .key = key};
    status = store_log_write_transaction(store, &operation, 1U);
    if (status == FKV_OK) {
        store_lock_acquire(store);
        entries_remove_at(store, position);
        store_lock_release(store);
    }
    return status;
}

/* Reports whether key is present after the first operations_before queued operations. */
static bool present_after(const struct fkv_store *store, size_t operations_before,
                          const uint8_t *key, size_t key_length)
{
    bool present = entries_contains(store, key, key_length);

    for (size_t index = 0U; index < operations_before; ++index) {
        const struct fkv_operation *operation = &store->operations[index];

        if (keys_equal(operation->key, operation->key_length, key, key_length)) {
            present = !operation->is_delete;
        }
    }
    return present;
}

static void queue_operation(struct fkv_store *store, bool is_delete, const uint8_t *key,
                            size_t key_length, const uint8_t *value, size_t value_length)
{
    struct fkv_operation *operation = &store->operations[store->operation_count];

    operation->is_delete = is_delete;
    operation->key_length = (uint8_t)key_length;
    fkv_copy_bytes(operation->key, key, key_length);
    operation->value_length = (uint16_t)value_length;
    if (value_length > 0U) {
        fkv_copy_bytes(operation->value, value, value_length);
    }
    store->operation_count += 1U;
}

/* Counts the queued operations in order. Every state along the way must stay within FKV_MAX_KEYS,
 * because the operations are applied in the same order after the write. */
static bool transaction_fits_key_limit(const struct fkv_store *store)
{
    size_t count = store->entry_count;

    for (size_t index = 0U; index < store->operation_count; ++index) {
        const struct fkv_operation *operation = &store->operations[index];

        if (operation->is_delete) {
            count -= 1U;
        } else if (!present_after(store, index, operation->key, operation->key_length)) {
            count += 1U;
        } else {
            /* A put to a key that is present leaves the count unchanged. */
        }
        if (count > FKV_MAX_KEYS) {
            return false;
        }
    }
    return true;
}

/* Describes the queued operations as records. The keys and values point into the queue. */
static void queued_records(const struct fkv_store *store, struct fkv_record *records)
{
    for (size_t index = 0U; index < store->operation_count; ++index) {
        const struct fkv_operation *operation = &store->operations[index];

        records[index].type = (uint8_t)(operation->is_delete ? FKV_RECORD_DELETE : FKV_RECORD_PUT);
        records[index].key_length = operation->key_length;
        records[index].value_length = operation->value_length;
        records[index].key = operation->key;
        records[index].value = operation->value;
    }
}

enum fkv_status fkv_transaction_begin(struct fkv_store *store)
{
    enum fkv_status status = check_open(store);

    if (status != FKV_OK) {
        return status;
    }
    if (store->transaction_open) {
        return FKV_TRANSACTION_STATE;
    }
    store->transaction_open = true;
    store->operation_count = 0U;
    return FKV_OK;
}

enum fkv_status fkv_transaction_put(struct fkv_store *store, const uint8_t *key, size_t key_length,
                                    const uint8_t *value, size_t value_length)
{
    enum fkv_status status = check_key_access(store, key, key_length);

    if (status != FKV_OK) {
        return status;
    }
    if (!store->transaction_open) {
        return FKV_TRANSACTION_STATE;
    }
    if (value_length > FKV_MAX_VALUE_BYTES || (value == NULL && value_length > 0U)) {
        return FKV_INVALID_ARGUMENT;
    }
    if (store->operation_count == FKV_MAX_TRANSACTION_OPERATIONS) {
        return FKV_CAPACITY;
    }
    queue_operation(store, false, key, key_length, value, value_length);
    return FKV_OK;
}

enum fkv_status fkv_transaction_delete(struct fkv_store *store, const uint8_t *key,
                                       size_t key_length)
{
    enum fkv_status status = check_key_access(store, key, key_length);

    if (status != FKV_OK) {
        return status;
    }
    if (!store->transaction_open) {
        return FKV_TRANSACTION_STATE;
    }
    if (store->operation_count == FKV_MAX_TRANSACTION_OPERATIONS) {
        return FKV_CAPACITY;
    }
    if (!present_after(store, store->operation_count, key, key_length)) {
        return FKV_NOT_FOUND;
    }
    queue_operation(store, true, key, key_length, NULL, 0U);
    return FKV_OK;
}

enum fkv_status fkv_transaction_commit(struct fkv_store *store)
{
    struct fkv_record records[FKV_MAX_TRANSACTION_OPERATIONS] = {0};
    enum fkv_status status = check_open(store);

    if (status != FKV_OK) {
        return status;
    }
    if (!store->transaction_open) {
        return FKV_TRANSACTION_STATE;
    }
    if (store->operation_count == 0U) {
        store->transaction_open = false;
        return FKV_OK;
    }
    if (!transaction_fits_key_limit(store)) {
        return FKV_CAPACITY;
    }
    queued_records(store, records);
    status = store_log_write_transaction(store, records, store->operation_count);
    if (status != FKV_OK) {
        return status;
    }
    store_lock_acquire(store);
    for (size_t index = 0U; index < store->operation_count; ++index) {
        if (store->operations[index].is_delete) {
            entries_remove(store, store->operations[index].key,
                           store->operations[index].key_length);
        } else {
            entries_put(store, store->operations[index].key, store->operations[index].key_length,
                        store->operations[index].value, store->operations[index].value_length);
        }
    }
    store_lock_release(store);
    store->transaction_open = false;
    store->operation_count = 0U;
    return FKV_OK;
}

enum fkv_status fkv_transaction_abort(struct fkv_store *store)
{
    enum fkv_status status = check_open(store);

    if (status != FKV_OK) {
        return status;
    }
    if (!store->transaction_open) {
        return FKV_TRANSACTION_STATE;
    }
    store->transaction_open = false;
    store->operation_count = 0U;
    return FKV_OK;
}

enum fkv_status fkv_close(struct fkv_store *store)
{
    enum fkv_status status = check_open(store);

    if (status != FKV_OK) {
        return status;
    }
    if (store->transaction_open) {
        return FKV_TRANSACTION_STATE;
    }
    if (store->session_started && !store->last_record_is_seal) {
        status = store_log_write_seal(store);
        if (status != FKV_OK) {
            return status;
        }
    }
    store_set_open(store, false);
    return FKV_OK;
}
