#include "store_log.h"

#include <stddef.h>

#include "codec.h"
#include "format.h"

/* Program units are at most this long, so every slot buffer has a fixed size. */
#define FKV_MAX_PROGRAM_UNIT_BYTES 32U
/* A slot holds one record padded to the program unit; the largest record is a put of the longest
 * key and value. */
#define FKV_SLOT_BUFFER_BYTES                                                                      \
    (FKV_RECORD_HEADER_BYTES + FKV_MAX_KEY_BYTES + FKV_MAX_VALUE_BYTES +                           \
     FKV_MAX_PROGRAM_UNIT_BYTES - 1U)

/* A failed erase or program closes the store, so that no later call reaches a flash whose state the
 * store does not know. */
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

enum fkv_status store_log_erase_sector(struct fkv_store *store, size_t sector_index)
{
    if (store->port.erase(store->port.context, sector_index) != FKV_PORT_OK) {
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

void store_log_clear_sector_marks(struct fkv_store *store)
{
    for (size_t sector = 0U; sector < FKV_MAX_SECTORS; ++sector) {
        store->sector_in_chain[sector] = false;
        store->sector_protected[sector] = false;
    }
}

/* Returns the lowest-indexed sector that is neither in the live chain nor protected, or the sector
 * count when every sector is in use. */
static size_t first_free_sector(const struct fkv_store *store)
{
    size_t sector = 0U;

    while (sector < store->port.sector_count &&
           (store->sector_in_chain[sector] || store->sector_protected[sector])) {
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

    if (sector == store->port.sector_count || store->next_sequence == FKV_NUMBER_EXHAUSTED) {
        return FKV_NO_SPACE;
    }
    status = store_log_erase_sector(store, sector);
    if (status != FKV_OK) {
        return status;
    }
    fkv_fill_bytes(slot, FKV_ERASED_BYTE, sizeof(slot));
    fkv_sector_header_encode(&header, slot);
    status =
        port_program(store, sector * store->port.sector_size_bytes, slot, header_slot_bytes(store));
    if (status != FKV_OK) {
        return status;
    }
    store->next_sequence = fkv_next_number(store->next_sequence);
    store->active_sector = sector;
    store->active_offset_bytes = header_slot_bytes(store);
    return FKV_OK;
}

static enum fkv_status program_record(struct fkv_store *store, size_t address_bytes,
                                      const struct fkv_record *record)
{
    uint8_t slot[FKV_SLOT_BUFFER_BYTES];
    enum fkv_status status;

    fkv_fill_bytes(slot, FKV_ERASED_BYTE, sizeof(slot));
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
        store->last_record_is_seal = record->type == FKV_RECORD_SEAL;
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

/* Writes the snapshot sector that starts a session: every live key as a put, then a commit. The
 * snapshot is a transaction of its own; the old chain and the protected sectors stay in use until
 * its commit is written. */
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
        store_log_clear_sector_marks(store);
        store->sector_in_chain[store->active_sector] = true;
        store->next_transaction = fkv_next_number(transaction);
        store->session_started = true;
    }
    return status;
}

/* A transaction takes one transaction number. The first write of a session also numbers the
 * snapshot that starts it. */
#define FKV_TRANSACTION_NUMBERS 1U
#define FKV_FIRST_WRITE_NUMBERS 2U

/* Returns true when the transaction counter still holds count numbers. */
static bool transaction_numbers_remain(const struct fkv_store *store, uint32_t count)
{
    return store->next_transaction != FKV_NUMBER_EXHAUSTED &&
           UINT32_MAX - store->next_transaction >= count - 1U;
}

enum fkv_status store_log_write_snapshot(struct fkv_store *store)
{
    if (!transaction_numbers_remain(store, FKV_TRANSACTION_NUMBERS)) {
        return FKV_NO_SPACE;
    }
    return write_snapshot(store);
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

enum fkv_status store_log_write_transaction(struct fkv_store *store,
                                            const struct fkv_record *operations,
                                            size_t operation_count)
{
    uint32_t transaction;
    enum fkv_status status = FKV_OK;

    if (!transaction_numbers_remain(store, store->session_started ? FKV_TRANSACTION_NUMBERS
                                                                  : FKV_FIRST_WRITE_NUMBERS)) {
        return FKV_NO_SPACE;
    }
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
        store->next_transaction = fkv_next_number(transaction);
    }
    return status;
}

/* Returns the number of the last committed transaction: UINT32_MAX when the counter is
 * exhausted. */
static uint32_t last_transaction(const struct fkv_store *store)
{
    return store->next_transaction == FKV_NUMBER_EXHAUSTED ? UINT32_MAX
                                                           : store->next_transaction - 1U;
}

enum fkv_status store_log_write_seal(struct fkv_store *store)
{
    struct fkv_record seal = {.type = FKV_RECORD_SEAL, .transaction = last_transaction(store)};
    enum fkv_status status = FKV_OK;

    if (record_slot_bytes(store, &seal) >
        store->port.sector_size_bytes - store->active_offset_bytes) {
        status = allocate_sector(store, false);
        if (status == FKV_OK) {
            store->sector_in_chain[store->active_sector] = true;
        }
    }
    if (status == FKV_OK) {
        status = append_record(store, &seal);
    }
    return status;
}
