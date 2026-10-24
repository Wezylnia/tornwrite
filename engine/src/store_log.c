#include "store_log.h"

#include <stddef.h>

#include "codec.h"
#include "format.h"
#include "sector_allocation.h"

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

/* Erases the next free sector and writes its header. The chain is not changed; the caller marks
 * the sector once the write that needs it has begun. */
static enum fkv_status allocate_sector(struct fkv_store *store, bool snapshot)
{
    size_t sector = sector_allocation_next_free(store);
    uint8_t slot[FKV_SLOT_BUFFER_BYTES];
    struct fkv_sector_header header = {store->next_sequence, snapshot};
    enum fkv_status status;

    if (sector == store->port.sector_count || store->next_sequence == FKV_NUMBER_EXHAUSTED) {
        return FKV_NO_SPACE;
    }
    store->last_allocated_sector = sector;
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

/* Writes a snapshot sector, which starts a session or compacts the chain: every live key as a put,
 * then a commit. The snapshot is a transaction of its own; the old chain and the protected sectors
 * stay in use until its commit is written, and then the snapshot's sector is the whole chain. */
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

/* A transaction takes one transaction number. A write that starts with a snapshot, the first of a
 * session or a compaction, also numbers the snapshot. */
#define FKV_TRANSACTION_NUMBERS    1U
#define FKV_SNAPSHOT_WRITE_NUMBERS 2U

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

static bool fits_in_active_sector(const struct fkv_store *store, size_t length_bytes)
{
    return length_bytes <= store->port.sector_size_bytes - store->active_offset_bytes;
}

/* Reports whether records of length_bytes compact the chain before they are written: the session
 * has started, they need a sector, and the chain already has as many sectors as its limit. */
static bool compacts_before(const struct fkv_store *store, size_t length_bytes)
{
    return store->session_started && !fits_in_active_sector(store, length_bytes) &&
           sector_allocation_chain_length(store) >= sector_allocation_chain_limit(&store->port);
}

/* Allocates the next free sector and adds it to the chain. */
static enum fkv_status allocate_chain_sector(struct fkv_store *store)
{
    enum fkv_status status = allocate_sector(store, false);

    if (status == FKV_OK) {
        store->sector_in_chain[store->active_sector] = true;
    }
    return status;
}

enum fkv_status store_log_write_transaction(struct fkv_store *store,
                                            const struct fkv_record *operations,
                                            size_t operation_count)
{
    size_t length_bytes = transaction_bytes(store, operations, operation_count);
    bool snapshot_first = !store->session_started || compacts_before(store, length_bytes);
    uint32_t transaction;
    enum fkv_status status = FKV_OK;

    if (!transaction_numbers_remain(store, snapshot_first ? FKV_SNAPSHOT_WRITE_NUMBERS
                                                          : FKV_TRANSACTION_NUMBERS)) {
        return FKV_NO_SPACE;
    }
    if (snapshot_first) {
        status = write_snapshot(store);
    }
    if (status == FKV_OK && !fits_in_active_sector(store, length_bytes)) {
        status = allocate_chain_sector(store);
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
    struct fkv_record seal = {.type = FKV_RECORD_SEAL};
    size_t length_bytes = record_slot_bytes(store, &seal);
    bool compacts = compacts_before(store, length_bytes);
    enum fkv_status status = FKV_OK;

    if (compacts && !transaction_numbers_remain(store, FKV_TRANSACTION_NUMBERS)) {
        return FKV_NO_SPACE;
    }
    if (compacts) {
        status = write_snapshot(store);
    }
    if (status == FKV_OK && !fits_in_active_sector(store, length_bytes)) {
        status = allocate_chain_sector(store);
    }
    if (status == FKV_OK) {
        seal.transaction = last_transaction(store);
        status = append_record(store, &seal);
    }
    return status;
}
