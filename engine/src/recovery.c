#include "recovery.h"

#include <stddef.h>

#include "codec.h"
#include "entries.h"
#include "format.h"
#include "sector_table.h"

/* Operations of a chain transaction, held until its commit is read. The puts of a snapshot are not
 * held: they are applied as they are read, so the queue needs room only for one transaction. */
#define FKV_PENDING_CAPACITY FKV_MAX_TRANSACTION_OPERATIONS
/* The largest record: a put of the longest key and value. */
#define FKV_MAX_RECORD_BYTES (FKV_RECORD_HEADER_BYTES + FKV_MAX_KEY_BYTES + FKV_MAX_VALUE_BYTES)

/* The sectors of the flash and what recovery has read so far: the operations of the open
 * transaction, the largest transaction number, whether the last valid record of the chain is a
 * seal, and whether any valid record of the chain follows the commit of its starting snapshot. */
struct scan_context {
    struct fkv_store *store;
    struct sector_table table;
    struct fkv_operation pending[FKV_PENDING_CAPACITY];
    size_t pending_count;
    uint32_t pending_transaction;
    uint32_t largest_transaction;
    bool chain_ends_with_seal;
    bool record_after_snapshot;
    bool candidate_applied;
};

/* How a sector is read. A candidate starting sector applies nothing until its first commit shows
 * whether its snapshot is acknowledged. A live read recovers the state; any other read finds the
 * sectors to protect, applies nothing, and leaves the record of the chain's end unchanged. */
struct sector_scan {
    bool live;
    bool apply;
    bool undecided;
    bool accepted;
};

/* What a read of one sector reports. accepted is set for a candidate whose first transaction is
 * acknowledged. ended_torn is set when the sector stops at a torn record. */
struct sector_outcome {
    bool accepted;
    bool ended_torn;
};

/* The starting sector of the live chain, as found by the search from the newest snapshot. */
struct chain_start {
    size_t position;
    bool found;
    bool ended_torn;
};

static enum fkv_status read_flash(const struct fkv_store *store, size_t address_bytes,
                                  uint8_t *buffer, size_t length_bytes)
{
    if (store->port.read(store->port.context, address_bytes, buffer, length_bytes) != FKV_PORT_OK) {
        return FKV_FLASH_ERROR;
    }
    return FKV_OK;
}

/* Reads the slot at address_bytes and classifies it. The record header is read first. The rest of
 * the record is read only when the header describes a record that fits in the sector, so every byte
 * of a record is read once. */
static enum fkv_status read_slot(const struct fkv_store *store, size_t address_bytes,
                                 size_t available_bytes, uint8_t *slot,
                                 enum fkv_slot_class *class_out, struct fkv_record *record_out)
{
    size_t head_bytes =
        available_bytes < FKV_RECORD_HEADER_BYTES ? available_bytes : FKV_RECORD_HEADER_BYTES;
    size_t extent_bytes = 0U;
    enum fkv_status status = read_flash(store, address_bytes, slot, head_bytes);

    if (status != FKV_OK) {
        return status;
    }
    if (head_bytes < FKV_RECORD_HEADER_BYTES) {
        *class_out = fkv_record_parse(slot, available_bytes, record_out);
        return FKV_OK;
    }
    *class_out = fkv_record_parse(slot, FKV_RECORD_HEADER_BYTES, record_out);
    extent_bytes = fkv_record_extent_bytes(slot);
    if (*class_out != FKV_SLOT_TORN || extent_bytes <= FKV_RECORD_HEADER_BYTES ||
        extent_bytes > available_bytes) {
        return FKV_OK;
    }
    status = read_flash(store, address_bytes + FKV_RECORD_HEADER_BYTES,
                        &slot[FKV_RECORD_HEADER_BYTES], extent_bytes - FKV_RECORD_HEADER_BYTES);
    if (status == FKV_OK) {
        *class_out = fkv_record_parse(slot, extent_bytes, record_out);
    }
    return status;
}

/* Drops the operations of the open transaction. The puts of an undecided candidate are removed from
 * the entry table too, since no commit has acknowledged them. */
static void discard_candidate(struct scan_context *context)
{
    if (context->candidate_applied) {
        entries_clear(context->store);
        context->candidate_applied = false;
    }
    context->pending_count = 0U;
}

/* Queues a put or delete. The record is copied, because the slot buffer is reused by the next read.
 * A record of another transaction discards the queued operations first. */
static enum fkv_status queue_recovered_operation(struct scan_context *context,
                                                 const struct fkv_record *record)
{
    struct fkv_operation *operation = NULL;

    if (context->pending_count > 0U && context->pending_transaction != record->transaction) {
        discard_candidate(context);
    }
    if (context->pending_count == FKV_PENDING_CAPACITY) {
        return FKV_CAPACITY;
    }
    if (context->pending_count == 0U) {
        context->pending_transaction = record->transaction;
    }
    operation = &context->pending[context->pending_count];
    operation->is_delete = record->type == FKV_RECORD_DELETE;
    operation->key_length = record->key_length;
    fkv_copy_bytes(operation->key, record->key, record->key_length);
    operation->value_length = record->value_length;
    if (record->value_length > 0U) {
        fkv_copy_bytes(operation->value, record->value, record->value_length);
    }
    context->pending_count += 1U;
    return FKV_OK;
}

/* Puts a key and its value into the entry table. A new key is refused when the table is full. */
static enum fkv_status apply_put(struct fkv_store *store, const uint8_t *key, size_t key_length,
                                 const uint8_t *value, size_t value_length)
{
    if (!entries_contains(store, key, key_length) && store->entry_count == FKV_MAX_KEYS) {
        return FKV_CAPACITY;
    }
    entries_put(store, key, key_length, value, value_length);
    return FKV_OK;
}

static enum fkv_status apply_operation(struct fkv_store *store,
                                       const struct fkv_operation *operation)
{
    if (operation->is_delete) {
        entries_remove(store, operation->key, operation->key_length);
        return FKV_OK;
    }
    return apply_put(store, operation->key, operation->key_length, operation->value,
                     operation->value_length);
}

static enum fkv_status apply_pending(struct scan_context *context)
{
    for (size_t index = 0U; index < context->pending_count; ++index) {
        enum fkv_status status = apply_operation(context->store, &context->pending[index]);

        if (status != FKV_OK) {
            return status;
        }
    }
    return FKV_OK;
}

/* Reads a commit. Its transaction is acknowledged when its count equals the number of operations of
 * that transaction read so far. An acknowledged transaction is applied when its sector applies. The
 * queue is cleared either way. */
static enum fkv_status read_commit(struct scan_context *context, struct sector_scan *scan,
                                   const struct fkv_record *commit)
{
    bool same_transaction =
        context->pending_count > 0U && context->pending_transaction == commit->transaction;
    size_t operations_read = same_transaction ? context->pending_count : 0U;
    bool acknowledged = fkv_load_u32(commit->value) == (uint32_t)operations_read;
    enum fkv_status status = FKV_OK;

    if (!same_transaction) {
        discard_candidate(context);
    }
    if (scan->undecided) {
        scan->undecided = false;
        scan->accepted = acknowledged;
        scan->apply = acknowledged && scan->live;
        if (scan->apply) {
            context->candidate_applied = false;
        } else {
            discard_candidate(context);
        }
        context->pending_count = 0U;
        return FKV_OK;
    }
    if (acknowledged && scan->apply && same_transaction) {
        status = apply_pending(context);
    }
    context->pending_count = 0U;
    return status;
}

/* Reads a put of an undecided candidate. A live candidate applies the put to the entry table as it
 * is read, and the table keeps it until the commit decides the candidate. Any other candidate only
 * counts the put, so its commit can be compared with the count. */
static enum fkv_status read_candidate_put(struct scan_context *context,
                                          const struct sector_scan *scan,
                                          const struct fkv_record *record)
{
    if (context->pending_count > 0U && context->pending_transaction != record->transaction) {
        discard_candidate(context);
    }
    if (context->pending_count == 0U) {
        context->pending_transaction = record->transaction;
    }
    if (scan->live) {
        const enum fkv_status status = apply_put(context->store, record->key, record->key_length,
                                                 record->value, record->value_length);
        if (status != FKV_OK) {
            return status;
        }
        context->candidate_applied = true;
    }
    context->pending_count += 1U;
    return FKV_OK;
}

static enum fkv_status read_record(struct scan_context *context, struct sector_scan *scan,
                                   const struct fkv_record *record)
{
    if (record->transaction > context->largest_transaction) {
        context->largest_transaction = record->transaction;
    }
    if (scan->live) {
        context->record_after_snapshot = context->record_after_snapshot || scan->apply;
        context->chain_ends_with_seal = record->type == FKV_RECORD_SEAL;
    }
    if (record->type == FKV_RECORD_COMMIT) {
        return read_commit(context, scan, record);
    }
    if (record->type == FKV_RECORD_SEAL) {
        discard_candidate(context);
        return FKV_OK;
    }
    if (scan->undecided && record->type == FKV_RECORD_PUT) {
        return read_candidate_put(context, scan, record);
    }
    if (scan->undecided) {
        discard_candidate(context);
        scan->undecided = false;
        scan->accepted = false;
        return FKV_OK;
    }
    return queue_recovered_operation(context, record);
}

/* Reads the records of a sector in order, up to its first empty slot, its end, or its first torn
 * record. A transaction lies in one sector, so the records of an earlier sector that wait for a
 * commit are discarded first. A candidate reports in outcome whether its first transaction is
 * acknowledged. A live candidate starts the chain anew, so the records of an earlier candidate do
 * not count. */
static enum fkv_status scan_sector(struct scan_context *context, size_t sector,
                                   struct sector_scan scan, struct sector_outcome *outcome)
{
    const struct fkv_flash_port *port = &context->store->port;
    size_t offset = fkv_round_up(FKV_SECTOR_HEADER_BYTES, port->program_unit_bytes);
    uint8_t slot[FKV_MAX_RECORD_BYTES];
    enum fkv_status status = FKV_OK;

    context->pending_count = 0U;
    outcome->ended_torn = false;
    if (scan.live && scan.undecided) {
        context->chain_ends_with_seal = false;
        context->record_after_snapshot = false;
    }
    bool sector_ended = false;
    while (!sector_ended && status == FKV_OK && offset < port->sector_size_bytes) {
        struct fkv_record record = {0};
        enum fkv_slot_class slot_class = FKV_SLOT_EMPTY;
        size_t address = (sector * port->sector_size_bytes) + offset;

        status = read_slot(context->store, address, port->sector_size_bytes - offset, slot,
                           &slot_class, &record);
        if (status == FKV_OK && slot_class == FKV_SLOT_VALID) {
            offset += fkv_round_up(fkv_record_size_bytes(record.key_length, record.value_length),
                                   port->program_unit_bytes);
            status = read_record(context, &scan, &record);
        } else {
            outcome->ended_torn = status == FKV_OK && slot_class == FKV_SLOT_TORN;
            sector_ended = true;
        }
    }
    if (scan.undecided) {
        discard_candidate(context);
    }
    outcome->accepted = scan.accepted;
    return status;
}

/* Searches the snapshot sectors below position end in the order, from the newest to the oldest.
 * The first one whose snapshot is acknowledged is the starting sector; a live search applies its
 * records as they are read. */
static enum fkv_status find_start(struct scan_context *context, size_t end, bool live,
                                  struct chain_start *start_out)
{
    const struct sector_scan candidate = {
        .live = live, .apply = false, .undecided = true, .accepted = false};

    start_out->found = false;
    start_out->position = 0U;
    start_out->ended_torn = false;
    for (size_t position = end; position > 0U; --position) {
        size_t sector = context->table.order[position - 1U];
        struct sector_outcome outcome = {false, false};
        enum fkv_status status = FKV_OK;

        if (!context->table.headers[sector].snapshot) {
            continue;
        }
        status = scan_sector(context, sector, candidate, &outcome);
        if (status != FKV_OK) {
            return status;
        }
        if (outcome.accepted) {
            start_out->found = true;
            start_out->position = position - 1U;
            start_out->ended_torn = outcome.ended_torn;
            return FKV_OK;
        }
    }
    return FKV_OK;
}

/* Joins the valid non-snapshot sectors after the starting sector. A sector joins only when its
 * sequence number is one more than that of the previous sector of the chain. The chain ends at the
 * first sector that does not join, and after a sector that ends in a torn record. A live chain is
 * applied and marked as the live chain, and its last sector becomes the most recently allocated
 * one, so that allocation continues after it; any other chain is marked as protected.
 * ended_torn_out tells whether the last sector of the chain ends in a torn record. */
static enum fkv_status join_chain(struct scan_context *context, const struct chain_start *start,
                                  bool live, bool *ended_torn_out)
{
    const struct sector_scan member = {
        .live = live, .apply = live, .undecided = false, .accepted = false};
    bool *marks = live ? context->store->sector_in_chain : context->store->sector_protected;
    size_t start_sector = context->table.order[start->position];
    uint32_t expected_sequence = context->table.headers[start_sector].sequence + 1U;
    bool ended_torn = start->ended_torn;
    enum fkv_status status = FKV_OK;

    marks[start_sector] = true;
    if (live) {
        context->store->last_allocated_sector = start_sector;
    }
    for (size_t position = start->position + 1U;
         position < context->table.valid_count && !ended_torn && status == FKV_OK; ++position) {
        size_t sector = context->table.order[position];
        struct sector_outcome outcome = {false, false};

        if (context->table.headers[sector].snapshot ||
            context->table.headers[sector].sequence != expected_sequence) {
            break;
        }
        marks[sector] = true;
        if (live) {
            context->store->last_allocated_sector = sector;
        }
        status = scan_sector(context, sector, member, &outcome);
        ended_torn = outcome.ended_torn;
        expected_sequence += 1U;
    }
    *ended_torn_out = ended_torn;
    return status;
}

/* Protects the chain that recovery would choose if the starting snapshot were rejected: the next
 * older acknowledged snapshot and the sectors that join it. The commit of the starting snapshot is
 * the last record of the live chain, so a later open may read it as torn and fall back to that
 * chain; the snapshot that open writes must not erase it. */
static enum fkv_status protect_fallback_chain(struct scan_context *context,
                                              const struct chain_start *start)
{
    struct chain_start fallback = {0U, false, false};
    bool ended_torn = false;
    enum fkv_status status = find_start(context, start->position, false, &fallback);

    if (status != FKV_OK || !fallback.found) {
        return status;
    }
    return join_chain(context, &fallback, false, &ended_torn);
}

enum fkv_status recovery_run(struct fkv_store *store, bool *snapshot_needed_out)
{
    struct scan_context context = {.store = store};
    struct chain_start start = {0U, false, false};
    bool ended_torn = false;
    enum fkv_status status = sector_table_read(store, &context.table);

    *snapshot_needed_out = false;
    if (status != FKV_OK || context.table.valid_count == 0U) {
        return status;
    }
    store->next_sequence = fkv_next_number(
        context.table.headers[context.table.order[context.table.valid_count - 1U]].sequence);
    status = find_start(&context, context.table.valid_count, true, &start);
    if (status == FKV_OK && start.found) {
        status = join_chain(&context, &start, true, &ended_torn);
    }
    if (status == FKV_OK && start.found) {
        *snapshot_needed_out = ended_torn || !context.chain_ends_with_seal;
    }
    if (status == FKV_OK && start.found && !context.record_after_snapshot) {
        status = protect_fallback_chain(&context, &start);
    }
    if (status == FKV_OK) {
        store->next_transaction = fkv_next_number(context.largest_transaction);
    }
    return status;
}
