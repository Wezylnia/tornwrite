#include <stddef.h>
#include <string.h>

#include "codec.h"
#include "flashkv/flashkv.h"
#include "format.h"

/* Program units are at most this long, so every slot buffer has a fixed size. */
#define FKV_MAX_PROGRAM_UNIT_BYTES 32U
/* A slot holds one record padded to the program unit; the largest record is a put of the longest
 * key and value. */
#define FKV_SLOT_BUFFER_BYTES                                                                      \
    (FKV_RECORD_HEADER_BYTES + FKV_MAX_KEY_BYTES + FKV_MAX_VALUE_BYTES +                           \
     FKV_MAX_PROGRAM_UNIT_BYTES - 1U)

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

/* A failed erase or program closes the store, so that no later call reaches a flash whose state the
 * store does not know. */
static enum fkv_status port_erase(struct fkv_store *store, size_t sector_index)
{
    if (store->port.erase(store->port.context, sector_index) != FKV_PORT_OK) {
        store->open = false;
        return FKV_FLASH_ERROR;
    }
    return FKV_OK;
}

static enum fkv_status port_program(struct fkv_store *store, size_t address_bytes,
                                    const uint8_t *buffer, size_t length_bytes)
{
    if (store->port.program(store->port.context, address_bytes, buffer, length_bytes) !=
        FKV_PORT_OK) {
        store->open = false;
        return FKV_FLASH_ERROR;
    }
    return FKV_OK;
}

static size_t header_slot_bytes(const struct fkv_store *store)
{
    return fkv_round_up(FKV_SECTOR_HEADER_BYTES, store->port.program_unit_bytes);
}

static size_t record_slot_bytes(const struct fkv_store *store, const struct fkv_record *record)
{
    return fkv_round_up(fkv_record_size_bytes(record->key_length, record->value_length),
                        store->port.program_unit_bytes);
}

static size_t commit_slot_bytes(const struct fkv_store *store)
{
    return fkv_round_up(fkv_record_size_bytes(0U, FKV_COMMIT_VALUE_BYTES),
                        store->port.program_unit_bytes);
}

/* Returns the lowest-indexed sector that the live chain does not use, or the sector count when
 * every sector is in use. */
static size_t first_free_sector(const struct fkv_store *store)
{
    size_t sector = 0U;

    while (sector < store->port.sector_count && store->sector_in_chain[sector]) {
        ++sector;
    }
    return sector;
}

/* Erases the first free sector and writes its header. The chain is not changed; the caller marks
 * the sector once the write that needs it has begun. */
static enum fkv_status allocate_sector(struct fkv_store *store, bool snapshot)
{
    size_t sector = first_free_sector(store);
    uint8_t slot[FKV_SLOT_BUFFER_BYTES];
    struct fkv_sector_header header = {store->next_sequence, snapshot};
    enum fkv_status status;

    if (sector == store->port.sector_count) {
        return FKV_NO_SPACE;
    }
    status = port_erase(store, sector);
    if (status != FKV_OK) {
        return status;
    }
    memset(slot, 0xFF, sizeof(slot));
    fkv_sector_header_encode(&header, slot);
    status =
        port_program(store, sector * store->port.sector_size_bytes, slot, header_slot_bytes(store));
    if (status != FKV_OK) {
        return status;
    }
    store->next_sequence += 1U;
    store->active_sector = sector;
    store->active_offset_bytes = header_slot_bytes(store);
    return FKV_OK;
}

static enum fkv_status program_record(struct fkv_store *store, size_t address_bytes,
                                      const struct fkv_record *record)
{
    uint8_t slot[FKV_SLOT_BUFFER_BYTES];
    enum fkv_status status;

    memset(slot, 0xFF, sizeof(slot));
    status = fkv_record_encode(record, slot);
    if (status != FKV_OK) {
        return status;
    }
    return port_program(store, address_bytes, slot, record_slot_bytes(store, record));
}

static enum fkv_status append_record(struct fkv_store *store, const struct fkv_record *record)
{
    size_t address =
        (store->active_sector * store->port.sector_size_bytes) + store->active_offset_bytes;
    enum fkv_status status = program_record(store, address, record);

    if (status == FKV_OK) {
        store->active_offset_bytes += record_slot_bytes(store, record);
    }
    return status;
}

static enum fkv_status append_commit(struct fkv_store *store, uint32_t transaction,
                                     size_t operation_count)
{
    uint8_t count[FKV_COMMIT_VALUE_BYTES];
    struct fkv_record commit = {.type = FKV_RECORD_COMMIT,
                                .transaction = transaction,
                                .value_length = FKV_COMMIT_VALUE_BYTES,
                                .value = count};

    fkv_store_u32(count, (uint32_t)operation_count);
    return append_record(store, &commit);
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

static void apply_put(struct fkv_store *store, const struct fkv_record *operation)
{
    bool found = false;
    size_t position = find_position(store, operation->key, operation->key_length, &found);
    struct fkv_entry *entry;

    if (!found) {
        make_room(store, position);
        store->entries[position].key_length = operation->key_length;
        memcpy(store->entries[position].key, operation->key, operation->key_length);
    }
    entry = &store->entries[position];
    entry->value_length = operation->value_length;
    if (operation->value_length > 0U) {
        memcpy(entry->value, operation->value, operation->value_length);
    }
}

/* Writes the snapshot sector that starts a session: every live key as a put, then a commit. The
 * snapshot is a transaction of its own; the old chain stays in use until its commit is written. */
static enum fkv_status write_snapshot(struct fkv_store *store)
{
    uint32_t transaction = store->next_transaction;
    enum fkv_status status = allocate_sector(store, true);

    for (size_t index = 0U; status == FKV_OK && index < store->entry_count; ++index) {
        const struct fkv_entry *entry = &store->entries[index];
        struct fkv_record put = {.type = FKV_RECORD_PUT,
                                 .transaction = transaction,
                                 .key_length = entry->key_length,
                                 .value_length = entry->value_length,
                                 .key = entry->key,
                                 .value = entry->value};

        status = append_record(store, &put);
    }
    if (status == FKV_OK) {
        status = append_commit(store, transaction, store->entry_count);
    }
    if (status == FKV_OK) {
        memset(store->sector_in_chain, 0, sizeof(store->sector_in_chain));
        store->sector_in_chain[store->active_sector] = true;
        store->next_transaction = transaction + 1U;
        store->session_started = true;
    }
    return status;
}

static size_t transaction_bytes(const struct fkv_store *store, const struct fkv_record *operations,
                                size_t operation_count)
{
    size_t total = commit_slot_bytes(store);

    for (size_t index = 0U; index < operation_count; ++index) {
        total += record_slot_bytes(store, &operations[index]);
    }
    return total;
}

/* Writes the operations and a commit as one transaction. The first write of a session starts with
 * the snapshot, and a transaction that does not fit the active sector goes to a new sector. The
 * caller applies the operations to RAM once this returns FKV_OK. */
static enum fkv_status write_transaction(struct fkv_store *store,
                                         const struct fkv_record *operations,
                                         size_t operation_count)
{
    uint32_t transaction;
    enum fkv_status status = FKV_OK;

    if (!store->session_started) {
        status = write_snapshot(store);
    }
    if (status == FKV_OK && transaction_bytes(store, operations, operation_count) >
                                store->port.sector_size_bytes - store->active_offset_bytes) {
        status = allocate_sector(store, false);
        if (status == FKV_OK) {
            store->sector_in_chain[store->active_sector] = true;
        }
    }
    transaction = store->next_transaction;
    for (size_t index = 0U; status == FKV_OK && index < operation_count; ++index) {
        struct fkv_record operation = operations[index];

        operation.transaction = transaction;
        status = append_record(store, &operation);
    }
    if (status == FKV_OK) {
        status = append_commit(store, transaction, operation_count);
    }
    if (status == FKV_OK) {
        store->next_transaction = transaction + 1U;
    }
    return status;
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
        status = port_erase(store, sector);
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
    status = write_transaction(store, &operation, 1U);
    if (status == FKV_OK) {
        apply_put(store, &operation);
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
    position = find_position(store, key, key_length, &found);
    if (!found) {
        return FKV_NOT_FOUND;
    }
    operation = (struct fkv_record){
        .type = FKV_RECORD_DELETE, .key_length = (uint8_t)key_length, .key = key};
    status = write_transaction(store, &operation, 1U);
    if (status == FKV_OK) {
        remove_position(store, position);
    }
    return status;
}
