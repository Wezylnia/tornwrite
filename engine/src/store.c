#include <stddef.h>
#include <string.h>

#include "flashkv/flashkv.h"
#include "format.h"
#include "store_log.h"

static bool program_unit_is_supported(size_t program_unit_bytes)
{
    return program_unit_bytes == 1U || program_unit_bytes == 2U || program_unit_bytes == 4U ||
           program_unit_bytes == 8U || program_unit_bytes == 16U || program_unit_bytes == 32U;
}

static bool port_is_complete(const struct fkv_flash_port *port)
{
    return port->read != NULL && port->program != NULL && port->erase != NULL;
}

/* The full snapshot and the largest transaction each fit in one sector together with its header. */
static bool sectors_hold_the_largest_transactions(const struct fkv_flash_port *port)
{
    size_t header = fkv_round_up(FKV_SECTOR_HEADER_BYTES, port->program_unit_bytes);
    size_t put = fkv_round_up(fkv_record_size_bytes(FKV_MAX_KEY_BYTES, FKV_MAX_VALUE_BYTES),
                              port->program_unit_bytes);
    size_t commit =
        fkv_round_up(fkv_record_size_bytes(0U, FKV_COMMIT_VALUE_BYTES), port->program_unit_bytes);
    size_t snapshot = header + (FKV_MAX_KEYS * put) + commit;
    size_t transaction = header + (FKV_MAX_TRANSACTION_OPERATIONS * put) + commit;

    return snapshot <= port->sector_size_bytes && transaction <= port->sector_size_bytes;
}

static enum fkv_status validate_port(const struct fkv_flash_port *port)
{
    if (!program_unit_is_supported(port->program_unit_bytes) || !port_is_complete(port) ||
        port->sector_size_bytes % port->program_unit_bytes != 0U || port->sector_count < 2U ||
        port->sector_count > FKV_MAX_SECTORS || !sectors_hold_the_largest_transactions(port)) {
        return FKV_INVALID_ARGUMENT;
    }
    return FKV_OK;
}

static void reset_state(struct fkv_store *store)
{
    store->open = false;
    store->entry_count = 0U;
    memset(store->sector_in_chain, 0, sizeof(store->sector_in_chain));
    store->active_sector = 0U;
    store->active_offset_bytes = store->port.sector_size_bytes;
    store->session_started = false;
    store->next_sequence = 1U;
    store->next_transaction = 1U;
    store->last_record_is_seal = false;
    store->transaction_open = false;
    store->operation_count = 0U;
}

/* Checks the port, copies it into the store, and resets the state. A refused port leaves the store
 * unchanged. */
static enum fkv_status begin_store(struct fkv_store *store, const struct fkv_flash_port *port)
{
    if (store == NULL || port == NULL || validate_port(port) != FKV_OK) {
        return FKV_INVALID_ARGUMENT;
    }
    store->port = *port;
    reset_state(store);
    return FKV_OK;
}

/* Compares two keys byte by byte, a shorter key that is a prefix of a longer one sorting first. */
static int compare_keys(const uint8_t *left, size_t left_length, const uint8_t *right,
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

/* Returns the position of key among the sorted entries, or the position where it would go.
 * found_out tells which. */
static size_t find_position(const struct fkv_store *store, const uint8_t *key, size_t key_length,
                            bool *found_out)
{
    size_t position = 0U;

    while (position < store->entry_count &&
           compare_keys(store->entries[position].key, store->entries[position].key_length, key,
                        key_length) < 0) {
        ++position;
    }
    *found_out = position < store->entry_count &&
                 compare_keys(store->entries[position].key, store->entries[position].key_length,
                              key, key_length) == 0;
    return position;
}

static void make_room(struct fkv_store *store, size_t position)
{
    memmove(&store->entries[position + 1U], &store->entries[position],
            (store->entry_count - position) * sizeof(store->entries[0]));
    store->entry_count += 1U;
}

static void remove_position(struct fkv_store *store, size_t position)
{
    memmove(&store->entries[position], &store->entries[position + 1U],
            (store->entry_count - position - 1U) * sizeof(store->entries[0]));
    store->entry_count -= 1U;
}

static void apply_put(struct fkv_store *store, const uint8_t *key, size_t key_length,
                      const uint8_t *value, size_t value_length)
{
    bool found = false;
    size_t position = find_position(store, key, key_length, &found);
    struct fkv_entry *entry;

    if (!found) {
        make_room(store, position);
        store->entries[position].key_length = (uint8_t)key_length;
        memcpy(store->entries[position].key, key, key_length);
    }
    entry = &store->entries[position];
    entry->value_length = (uint16_t)value_length;
    if (value_length > 0U) {
        memcpy(entry->value, value, value_length);
    }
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

/* Reads the first header of every sector. A valid header means the flash holds a store, which needs
 * recovery; garbage and erased headers are free sectors. */
static enum fkv_status check_for_store(struct fkv_store *store)
{
    uint8_t header[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header decoded = {0U, false};

    for (size_t sector = 0U; sector < store->port.sector_count; ++sector) {
        if (store->port.read(store->port.context, sector * store->port.sector_size_bytes, header,
                             sizeof(header)) != FKV_PORT_OK) {
            return FKV_FLASH_ERROR;
        }
        if (fkv_sector_header_parse(header, &decoded) == FKV_SECTOR_VALID) {
            return FKV_RECOVERY_REQUIRED;
        }
    }
    return FKV_OK;
}

enum fkv_status fkv_format(struct fkv_store *store, const struct fkv_flash_port *port)
{
    enum fkv_status status = begin_store(store, port);

    for (size_t sector = 0U; status == FKV_OK && sector < store->port.sector_count; ++sector) {
        status = store_log_erase_sector(store, sector);
    }
    if (status == FKV_OK) {
        store->open = true;
    }
    return status;
}

enum fkv_status fkv_open(struct fkv_store *store, const struct fkv_flash_port *port)
{
    enum fkv_status status = begin_store(store, port);

    if (status == FKV_OK) {
        status = check_for_store(store);
    }
    if (status == FKV_OK) {
        store->open = true;
    }
    return status;
}

enum fkv_status fkv_get(struct fkv_store *store, const uint8_t *key, size_t key_length,
                        uint8_t *value, size_t capacity, size_t *length_out)
{
    enum fkv_status status = check_key_access(store, key, key_length);
    bool found = false;
    size_t position;

    if (status != FKV_OK) {
        return status;
    }
    if (length_out == NULL) {
        return FKV_INVALID_ARGUMENT;
    }
    position = find_position(store, key, key_length, &found);
    if (!found) {
        return FKV_NOT_FOUND;
    }
    *length_out = store->entries[position].value_length;
    if (capacity < *length_out) {
        return FKV_BUFFER_TOO_SMALL;
    }
    if (*length_out > 0U) {
        memcpy(value, store->entries[position].value, *length_out);
    }
    return FKV_OK;
}

enum fkv_status fkv_put(struct fkv_store *store, const uint8_t *key, size_t key_length,
                        const uint8_t *value, size_t value_length)
{
    enum fkv_status status = check_key_access(store, key, key_length);
    bool found = false;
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
    find_position(store, key, key_length, &found);
    if (!found && store->entry_count == FKV_MAX_KEYS) {
        return FKV_CAPACITY;
    }
    operation = (struct fkv_record){.type = FKV_RECORD_PUT,
                                    .key_length = (uint8_t)key_length,
                                    .value_length = (uint16_t)value_length,
                                    .key = key,
                                    .value = value};
    status = store_log_write_transaction(store, &operation, 1U);
    if (status == FKV_OK) {
        apply_put(store, operation.key, operation.key_length, operation.value,
                  operation.value_length);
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
    position = find_position(store, key, key_length, &found);
    if (!found) {
        return FKV_NOT_FOUND;
    }
    operation = (struct fkv_record){
        .type = FKV_RECORD_DELETE, .key_length = (uint8_t)key_length, .key = key};
    status = store_log_write_transaction(store, &operation, 1U);
    if (status == FKV_OK) {
        remove_position(store, position);
    }
    return status;
}

/* Reports whether key is present after the first operations_before queued operations. */
static bool present_after(const struct fkv_store *store, size_t operations_before,
                          const uint8_t *key, size_t key_length)
{
    bool present = false;

    find_position(store, key, key_length, &present);
    for (size_t index = 0U; index < operations_before; ++index) {
        const struct fkv_operation *operation = &store->operations[index];

        if (compare_keys(operation->key, operation->key_length, key, key_length) == 0) {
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
    memcpy(operation->key, key, key_length);
    operation->value_length = (uint16_t)value_length;
    if (value_length > 0U) {
        memcpy(operation->value, value, value_length);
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

static void remove_key(struct fkv_store *store, const uint8_t *key, size_t key_length)
{
    bool found = false;
    size_t position = find_position(store, key, key_length, &found);

    if (found) {
        remove_position(store, position);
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
    for (size_t index = 0U; index < store->operation_count; ++index) {
        if (store->operations[index].is_delete) {
            remove_key(store, store->operations[index].key, store->operations[index].key_length);
        } else {
            apply_put(store, store->operations[index].key, store->operations[index].key_length,
                      store->operations[index].value, store->operations[index].value_length);
        }
    }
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
    store->open = false;
    return FKV_OK;
}
