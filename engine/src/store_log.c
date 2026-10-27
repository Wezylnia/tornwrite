#include "store_log.h"

#include <stddef.h>
#include <stdint.h>

#include "anchor_log.h"
#include "codec.h"
#include "format.h"
#include "sector_allocation.h"
#include "store_lock.h"

/* Program units are at most this long, so every slot buffer has a fixed size. */
#define FKV_MAX_PROGRAM_UNIT_BYTES 32U
/* A slot holds one record padded to the program unit; the largest record is a put of the longest
 * key and value. */
#define FKV_SLOT_BUFFER_BYTES                                                                      \
    (FKV_RECORD_HEADER_BYTES + FKV_MAX_KEY_BYTES + FKV_MAX_VALUE_BYTES +                           \
     FKV_MAX_PROGRAM_UNIT_BYTES - 1U)

/* Programs through the port. A failed program is reported; the caller marks its sector failed. */
static enum fkv_status port_program(const struct fkv_store *store, size_t address_bytes,
                                    const uint8_t *buffer, size_t length_bytes)
{
    if (store->port.program(store->port.context, address_bytes, buffer, length_bytes) !=
        FKV_PORT_OK) {
        return FKV_FLASH_ERROR;
    }
    return FKV_OK;
}

enum fkv_status store_log_erase_sector(struct fkv_store *store, size_t sector_index)
{
    if (store->port.erase(store->port.context, sector_index) != FKV_PORT_OK) {
        store_set_open(store, false);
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
    }
}

/* Records that a data sector failed in this session. */
static void mark_failed(struct fkv_store *store, size_t sector)
{
    store->sector_failed[sector] = true;
}

/* Erases sector and writes its header with the next sequence number, which becomes the active
 * sequence. The number is used up even when the program fails, so no two headers that a program may
 * have written share it. Returns false when the erase or the header program fails. */
static bool prepare_sector(struct fkv_store *store, size_t sector, bool snapshot)
{
    uint8_t slot[FKV_SLOT_BUFFER_BYTES];
    struct fkv_sector_header header = {store->next_sequence, snapshot};
    enum fkv_status status = FKV_OK;

    if (store->port.erase(store->port.context, sector) != FKV_PORT_OK) {
        return false;
    }
    fkv_fill_bytes(slot, FKV_ERASED_BYTE, sizeof(slot));
    fkv_sector_header_encode(&header, slot);
    status =
        port_program(store, sector * store->port.sector_size_bytes, slot, header_slot_bytes(store));
    store->next_sequence = fkv_next_number(store->next_sequence);
    store->active_sequence = header.sequence;
    return status == FKV_OK;
}

/* Returns the status of an allocation that finds no sector: FLASH_ERROR, closing the store, when a
 * sector has failed in this session, and NO_SPACE otherwise. */
static enum fkv_status no_sector_left(struct fkv_store *store)
{
    for (size_t sector = 0U; sector < sector_allocation_data_sector_count(&store->port); ++sector) {
        if (store->sector_failed[sector]) {
            store_set_open(store, false);
            return FKV_FLASH_ERROR;
        }
    }
    return FKV_NO_SPACE;
}

/* Appends an anchor when the next sequence number lies above the span of the newest anchor. The
 * anchor names the newest committed snapshot, or the initial anchor when the store has none, so the
 * walk from it reaches the snapshot. When the anchor fails or the span is still exceeded, closes
 * the store and returns FLASH_ERROR. */
static enum fkv_status reserve_sequence(struct fkv_store *store)
{
    const uint32_t span = (uint32_t)sector_allocation_sequence_span(&store->port);
    enum fkv_status status = FKV_OK;

    if (store->next_sequence <= store->anchored_sequence ||
        store->next_sequence - store->anchored_sequence <= span) {
        return FKV_OK;
    }
    if (store->snapshot_known) {
        status = anchor_log_append(store, store->snapshot_sequence, store->snapshot_sector);
    } else {
        status = anchor_log_append(store, 0U, 0U);
    }
    if (status == FKV_OK && store->next_sequence - store->anchored_sequence > span) {
        status = FKV_FLASH_ERROR;
    }
    if (status != FKV_OK) {
        store_set_open(store, false);
    }
    return status;
}

/* Erases the next free data sector and writes its header. When reserves is set, the sequence
 * reservation is checked first. A sector whose erase or header program fails is marked failed. A
 * snapshot moves on to the next free sector, since it starts a chain of its own. A chain sector
 * stops with FLASH_ERROR and sets chain_broken_out: the write is then redone as a snapshot, so that
 * the anchor walk never has to cross a failed sector to reach an acknowledged transaction. The
 * chain is not changed; the caller marks the sector once the write that needs it has begun. */
static enum fkv_status allocate_sector(struct fkv_store *store, bool snapshot, bool reserves,
                                       bool *chain_broken_out)
{
    const size_t data_sectors = sector_allocation_data_sector_count(&store->port);

    *chain_broken_out = false;
    for (size_t attempt = 0U; attempt < data_sectors; ++attempt) {
        size_t sector = sector_allocation_next_free(store);
        enum fkv_status status = FKV_OK;

        if (sector == data_sectors) {
            return no_sector_left(store);
        }
        if (store->next_sequence == FKV_NUMBER_EXHAUSTED) {
            return FKV_NO_SPACE;
        }
        status = reserves ? reserve_sequence(store) : FKV_OK;
        if (status != FKV_OK) {
            return status;
        }
        store->last_allocated_sector = sector;
        if (prepare_sector(store, sector, snapshot)) {
            store->active_sector = sector;
            store->active_offset_bytes = header_slot_bytes(store);
            return FKV_OK;
        }
        mark_failed(store, sector);
        if (!snapshot) {
            *chain_broken_out = true;
            return FKV_FLASH_ERROR;
        }
    }
    return no_sector_left(store);
}

static enum fkv_status program_record(const struct fkv_store *store, size_t address_bytes,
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

/* Writes the records of a snapshot of the live entries into the active sector. */
static enum fkv_status write_snapshot_records(struct fkv_store *store, uint32_t transaction)
{
    enum fkv_status status = FKV_OK;

    for (size_t index = 0U; status == FKV_OK && index < store->table.entry_count; ++index) {
        const struct fkv_entry *entry = &store->table.entries[index];
        struct fkv_record put = {.type = FKV_RECORD_PUT,
                                 .transaction = transaction,
                                 .key_length = entry->key_length,
                                 .value_length = entry->value_length,
                                 .key = entry->key,
                                 .value = entry->value};

        status = append_record(store, &put);
    }
    if (status == FKV_OK) {
        status = append_commit(store, transaction, store->table.entry_count);
    }
    return status;
}

/* The snapshot that an open writes of the recovered state, and the snapshot of a write or a close,
 * which starts a session or compacts the chain. */
enum snapshot_purpose { SNAPSHOT_OF_OPEN, SNAPSHOT_OF_WRITE };

/* Writes a snapshot sector: every live key as a put, then a commit. The snapshot is a transaction
 * of its own; the old chain stays in use until its commit is written, and then the sector of the
 * snapshot is the whole chain. A record that fails marks its sector failed, and the snapshot is
 * written again in another one. The commit is then anchored, and the snapshot is acknowledged only
 * when its anchor reads back; the anchor of an open's snapshot is the first after the scan
 * (anchor_log_append_after_scan). When the anchor fails, the store is closed and FLASH_ERROR is
 * returned. Each sector of a write's snapshot first checks the sequence reservation. */
static enum fkv_status write_snapshot(struct fkv_store *store, enum snapshot_purpose purpose)
{
    const bool reserves = purpose == SNAPSHOT_OF_WRITE;
    const size_t data_sectors = sector_allocation_data_sector_count(&store->port);
    uint32_t transaction = store->next_transaction;
    enum fkv_status status = FKV_FLASH_ERROR;
    bool records_failed = true;

    for (size_t attempt = 0U; records_failed && attempt < data_sectors; ++attempt) {
        bool chain_broken = false;

        status = allocate_sector(store, true, reserves, &chain_broken);
        records_failed = false;
        if (status == FKV_OK) {
            status = write_snapshot_records(store, transaction);
            records_failed = status == FKV_FLASH_ERROR;
        }
        if (records_failed) {
            mark_failed(store, store->active_sector);
        }
    }
    if (records_failed) {
        store_set_open(store, false);
    }
    if (status != FKV_OK) {
        return status;
    }
    status = purpose == SNAPSHOT_OF_OPEN
                 ? anchor_log_append_after_scan(store, store->active_sequence, store->active_sector)
                 : anchor_log_append(store, store->active_sequence, store->active_sector);
    if (status != FKV_OK) {
        store_set_open(store, false);
        return status;
    }
    store_log_clear_sector_marks(store);
    store->sector_in_chain[store->active_sector] = true;
    store->next_transaction = fkv_next_number(transaction);
    store->session_started = true;
    store->snapshot_known = true;
    store->snapshot_sector = store->active_sector;
    store->snapshot_sequence = store->active_sequence;
    return FKV_OK;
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

/* Writes the snapshot that an open makes of the recovered state. Its numbers start above the span
 * of the newest anchor, so its sectors do not check the sequence reservation: the anchor that the
 * snapshot's commit writes names it, and the walk of the next open starts there. When the sequence
 * or the transaction numbers are used up, writes nothing and returns OK: the session has then not
 * started, so every write of it returns NO_SPACE before any flash call and the flash stays as the
 * open found it. */
enum fkv_status store_log_write_snapshot(struct fkv_store *store)
{
    if (store->next_sequence == FKV_NUMBER_EXHAUSTED ||
        !transaction_numbers_remain(store, FKV_TRANSACTION_NUMBERS)) {
        return FKV_OK;
    }
    return write_snapshot(store, SNAPSHOT_OF_OPEN);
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

/* Allocates the next free sector and adds it to the chain. chain_broken_out tells whether the write
 * must be redone as a snapshot after a failed erase or header program. */
static enum fkv_status allocate_chain_sector(struct fkv_store *store, bool *chain_broken_out)
{
    enum fkv_status status = allocate_sector(store, false, true, chain_broken_out);

    if (status == FKV_OK) {
        store->sector_in_chain[store->active_sector] = true;
    }
    return status;
}

/* Writes the records of a transaction and its commit into the active sector. */
static enum fkv_status write_transaction_records(struct fkv_store *store,
                                                 const struct fkv_record *operations,
                                                 size_t operation_count, uint32_t transaction)
{
    enum fkv_status status = FKV_OK;

    for (size_t index = 0U; status == FKV_OK && index < operation_count; ++index) {
        struct fkv_record operation = operations[index];

        operation.transaction = transaction;
        status = append_record(store, &operation);
    }
    if (status == FKV_OK) {
        status = append_commit(store, transaction, operation_count);
    }
    return status;
}

/* One attempt of a transaction: a snapshot first when the session has not started, when the chain
 * is at its limit, or when compact asks for it after a failed attempt; then a new sector when the
 * records do not fit; then the records. redo_out tells whether the write must be redone after a
 * compaction: a record failed in the active sector, which is marked failed and whose transaction
 * number is used up, or a sector of the chain could not be prepared. */
static enum fkv_status write_transaction_once(struct fkv_store *store,
                                              const struct fkv_record *operations,
                                              size_t operation_count, bool compact, bool *redo_out)
{
    size_t length_bytes = transaction_bytes(store, operations, operation_count);
    bool snapshot_first =
        compact || !store->session_started || compacts_before(store, length_bytes);
    uint32_t transaction;
    enum fkv_status status = FKV_OK;

    *redo_out = false;
    if (!transaction_numbers_remain(store, snapshot_first ? FKV_SNAPSHOT_WRITE_NUMBERS
                                                          : FKV_TRANSACTION_NUMBERS)) {
        return FKV_NO_SPACE;
    }
    if (snapshot_first) {
        status = write_snapshot(store, SNAPSHOT_OF_WRITE);
    }
    if (status == FKV_OK && !fits_in_active_sector(store, length_bytes)) {
        status = allocate_chain_sector(store, redo_out);
    }
    if (status != FKV_OK) {
        return status;
    }
    transaction = store->next_transaction;
    status = write_transaction_records(store, operations, operation_count, transaction);
    store->next_transaction = fkv_next_number(transaction);
    if (status == FKV_FLASH_ERROR) {
        mark_failed(store, store->active_sector);
        *redo_out = true;
    }
    return status;
}

enum fkv_status store_log_write_transaction(struct fkv_store *store,
                                            const struct fkv_record *operations,
                                            size_t operation_count)
{
    bool redo = false;
    enum fkv_status status =
        write_transaction_once(store, operations, operation_count, false, &redo);

    for (size_t attempt = 0U; redo && attempt < sector_allocation_data_sector_count(&store->port);
         ++attempt) {
        status = write_transaction_once(store, operations, operation_count, true, &redo);
    }
    if (redo) {
        store_set_open(store, false);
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

/* One attempt of the seal, compacting first when the chain is at its limit or when compact asks for
 * it after a failed attempt. redo_out tells whether the seal must be redone after a compaction: the
 * seal record failed in the active sector, which is marked failed, or a sector of the chain could
 * not be prepared. */
static enum fkv_status write_seal_once(struct fkv_store *store, bool compact, bool *redo_out)
{
    struct fkv_record seal = {.type = FKV_RECORD_SEAL};
    size_t length_bytes = record_slot_bytes(store, &seal);
    bool compacts = compact || compacts_before(store, length_bytes);
    enum fkv_status status = FKV_OK;

    *redo_out = false;
    if (compacts && !transaction_numbers_remain(store, FKV_TRANSACTION_NUMBERS)) {
        return FKV_NO_SPACE;
    }
    if (compacts) {
        status = write_snapshot(store, SNAPSHOT_OF_WRITE);
    }
    if (status == FKV_OK && !fits_in_active_sector(store, length_bytes)) {
        status = allocate_chain_sector(store, redo_out);
    }
    if (status == FKV_OK) {
        seal.transaction = last_transaction(store);
        status = append_record(store, &seal);
        if (status == FKV_FLASH_ERROR) {
            mark_failed(store, store->active_sector);
            *redo_out = true;
        }
    }
    return status;
}

enum fkv_status store_log_write_seal(struct fkv_store *store)
{
    bool redo = false;
    enum fkv_status status = write_seal_once(store, false, &redo);

    for (size_t attempt = 0U; redo && attempt < sector_allocation_data_sector_count(&store->port);
         ++attempt) {
        status = write_seal_once(store, true, &redo);
    }
    if (redo) {
        store_set_open(store, false);
    }
    return status;
}
