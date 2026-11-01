#include "recovery.h"

#include <stddef.h>
#include <stdint.h>

#include "anchor_log.h"
#include "codec.h"
#include "entries.h"
#include "format.h"
#include "sector_allocation.h"
#include "sector_table.h"

/* Operations of a chain transaction, held until its commit is read. The entries of a snapshot are
 * not held: they are applied as they are read, so the queue needs room only for one transaction. */
#define FKV_PENDING_CAPACITY FKV_MAX_TRANSACTION_OPERATIONS

/* The sectors that one recovery walk reads, and what it has read from them: the sectors in the
 * order of the walk, the entries and the operations records of the open transaction, the largest
 * transaction number, whether the last valid record of the chain is a seal, and, once a snapshot is
 * acknowledged, the starting sector of the live chain and whether the chain ends in a torn record.
 */
struct scan_context {
    struct fkv_store *store;
    struct sector_table table;
    /* The queue of the open transaction, held in the store's transaction buffer. The open runs on a
     * closed store, and reset_state zeroes the transaction's operation count before the scan, so no
     * transaction holds the buffer while the open does. The bytes that the open leaves in it are
     * overwritten by a transaction before that transaction reads them. */
    struct fkv_operation *pending;
    size_t pending_count;
    size_t pending_records;
    uint32_t pending_transaction;
    uint32_t largest_transaction;
    bool candidate_applied;
    bool found;
};

/* How a sector is read. An undecided sector is a candidate starting sector: its puts are applied as
 * they are read, and its first commit decides whether its snapshot is acknowledged. A member of the
 * live chain applies every acknowledged transaction it holds. */
struct sector_scan {
    bool undecided;
    bool apply;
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

static void clear_pending(struct scan_context *context)
{
    context->pending_count = 0U;
    context->pending_records = 0U;
}

/* Drops the operations of the open transaction. The entries of an undecided candidate are removed
 * from the entry table too, since no commit has acknowledged them. */
static void discard_candidate(struct scan_context *context)
{
    if (context->candidate_applied) {
        entries_clear(&context->store->table);
        context->candidate_applied = false;
    }
    clear_pending(context);
}

/* Starts an operations record of transaction. The operations queued for another transaction are
 * discarded first, since a transaction lies in one sector. */
static void start_record(struct scan_context *context, uint32_t transaction)
{
    if (context->pending_records > 0U && context->pending_transaction != transaction) {
        discard_candidate(context);
    }
    if (context->pending_records == 0U) {
        context->pending_transaction = transaction;
    }
}

/* Puts a key and its value into the entry table. A new key is refused when the table is full. */
static enum fkv_status apply_put(struct fkv_store *store, const uint8_t *key, size_t key_length,
                                 const uint8_t *value, size_t value_length)
{
    if (!entries_contains(&store->table, key, key_length) &&
        store->table.entry_count == FKV_MAX_KEYS) {
        return FKV_CAPACITY;
    }
    entries_put(&store->table, key, key_length, value, value_length);
    return FKV_OK;
}

static enum fkv_status apply_operation(struct fkv_store *store,
                                       const struct fkv_operation *operation)
{
    if (operation->is_delete) {
        entries_remove(&store->table, operation->key, operation->key_length);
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

/* Reads a commit. Its transaction is acknowledged when its count equals the number of operations
 * records of that transaction read so far. An acknowledged transaction is applied when its sector
 * applies. The queue is cleared either way. */
static enum fkv_status read_commit(struct scan_context *context, struct sector_scan *scan,
                                   const struct fkv_record *commit)
{
    bool same_transaction =
        context->pending_records > 0U && context->pending_transaction == commit->transaction;
    size_t records_read = same_transaction ? context->pending_records : 0U;
    bool acknowledged = fkv_load_u32(commit->value) == (uint32_t)records_read;
    enum fkv_status status = FKV_OK;

    if (!same_transaction) {
        discard_candidate(context);
    }
    if (scan->undecided) {
        scan->undecided = false;
        scan->accepted = acknowledged;
        scan->apply = acknowledged;
        if (scan->apply) {
            context->candidate_applied = false;
        } else {
            discard_candidate(context);
        }
        clear_pending(context);
        return FKV_OK;
    }
    if (acknowledged && scan->apply && same_transaction) {
        status = apply_pending(context);
    }
    clear_pending(context);
    return status;
}

/* Reads an entry put of an undecided candidate. The put is applied to the entry table as it is
 * read, and the table keeps it until the commit decides the candidate. */
static enum fkv_status read_candidate_put(struct scan_context *context,
                                          const struct fkv_entry_ref *entry)
{
    enum fkv_status status =
        apply_put(context->store, entry->key, entry->key_length, entry->value, entry->value_length);

    if (status != FKV_OK) {
        return status;
    }
    context->candidate_applied = true;
    context->pending_count += 1U;
    return FKV_OK;
}

/* Queues an entry of the open transaction. The operation is copied, because the slot buffer is
 * reused by the next read. */
static enum fkv_status queue_entry(struct scan_context *context, const struct fkv_entry_ref *entry)
{
    struct fkv_operation *operation = NULL;

    if (context->pending_count == FKV_PENDING_CAPACITY) {
        return FKV_CAPACITY;
    }
    operation = &context->pending[context->pending_count];
    operation->is_delete = entry->is_delete;
    operation->key_length = entry->key_length;
    fkv_copy_bytes(operation->key, entry->key, entry->key_length);
    operation->value_length = entry->value_length;
    fkv_copy_bytes(operation->value, entry->value, entry->value_length);
    context->pending_count += 1U;
    return FKV_OK;
}

/* Reads one entry of an operations record. An undecided candidate takes puts only: a delete ends it
 * as a snapshot, so it is not accepted. */
static enum fkv_status read_entry(struct scan_context *context, struct sector_scan *scan,
                                  const struct fkv_entry_ref *entry)
{
    if (!scan->undecided) {
        return queue_entry(context, entry);
    }
    if (entry->is_delete) {
        discard_candidate(context);
        scan->undecided = false;
        scan->accepted = false;
        return FKV_OK;
    }
    return read_candidate_put(context, entry);
}

/* Reads the entries of an operations record in order. The payload was checked when the record was
 * read, so every entry parses and the offset advances. */
static enum fkv_status read_operations(struct scan_context *context, struct sector_scan *scan,
                                       const struct fkv_record *record)
{
    size_t offset = 0U;
    enum fkv_status status = FKV_OK;

    start_record(context, record->transaction);
    context->pending_records += 1U;
    while (status == FKV_OK && offset < record->value_length) {
        struct fkv_entry_ref entry = {0};
        size_t extent =
            fkv_entry_parse(&record->value[offset], record->value_length - offset, &entry);

        if (extent == 0U) {
            return FKV_FLASH_ERROR;
        }
        offset += extent;
        status = read_entry(context, scan, &entry);
    }
    return status;
}

static enum fkv_status read_record(struct scan_context *context, struct sector_scan *scan,
                                   const struct fkv_record *record)
{
    if (record->transaction > context->largest_transaction) {
        context->largest_transaction = record->transaction;
    }
    if (record->type == FKV_RECORD_COMMIT) {
        return read_commit(context, scan, record);
    }
    if (record->type == FKV_RECORD_SEAL) {
        discard_candidate(context);
        return FKV_OK;
    }
    return read_operations(context, scan, record);
}

/* Reads the records of a sector in order, up to its first empty slot, its end, or its first torn
 * record. A transaction lies in one sector, so the records of an earlier sector that wait for a
 * commit are discarded first. A candidate reports in outcome whether its first transaction is
 * acknowledged. A candidate starts the chain anew, so the records of an earlier candidate do not
 * count. */
static enum fkv_status scan_sector(struct scan_context *context, size_t sector,
                                   struct sector_scan scan, struct sector_outcome *outcome)
{
    const struct fkv_flash_port *port = &context->store->port;
    size_t offset = fkv_round_up(FKV_SECTOR_HEADER_BYTES, port->program_unit_bytes);
    uint8_t slot[FKV_MAX_RECORD_BYTES];
    enum fkv_status status = FKV_OK;
    bool sector_ended = false;

    clear_pending(context);
    outcome->ended_torn = false;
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

/* Searches the snapshot sectors below position end in the order, from the newest to the oldest. The
 * first one whose snapshot is acknowledged is the starting sector, and its records are applied as
 * they are read. */
static enum fkv_status find_start(struct scan_context *context, size_t end,
                                  struct chain_start *start_out)
{
    const struct sector_scan candidate = {.undecided = true, .apply = false, .accepted = false};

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
 * first sector that does not join, and after a sector that ends in a torn record. Its sectors are
 * marked as the live chain, and its last sector becomes the most recently allocated one, so that
 * allocation continues after it. ended_torn tells whether the last sector of the chain ends in a
 * torn record. */
static enum fkv_status join_chain(struct scan_context *context, const struct chain_start *start)
{
    const struct sector_scan member = {.undecided = false, .apply = true, .accepted = false};
    size_t start_sector = context->table.order[start->position];
    uint32_t expected_sequence = context->table.headers[start_sector].sequence + 1U;
    bool ended_torn = start->ended_torn;
    enum fkv_status status = FKV_OK;

    context->store->sector_in_chain[start_sector] = true;
    context->store->last_allocated_sector = start_sector;
    for (size_t position = start->position + 1U;
         position < context->table.valid_count && !ended_torn && status == FKV_OK; ++position) {
        size_t sector = context->table.order[position];
        struct sector_outcome outcome = {false, false};

        if (context->table.headers[sector].snapshot ||
            context->table.headers[sector].sequence != expected_sequence) {
            break;
        }
        context->store->sector_in_chain[sector] = true;
        context->store->last_allocated_sector = sector;
        status = scan_sector(context, sector, member, &outcome);
        ended_torn = outcome.ended_torn;
        expected_sequence += 1U;
    }
    return status;
}

/* Recovers the live chain from the sectors of context->table: the newest acknowledged snapshot
 * starts it, and the sectors that follow it join it. Sets found when a snapshot is acknowledged. */
static enum fkv_status recover_live_chain(struct scan_context *context)
{
    struct chain_start start = {0U, false, false};
    enum fkv_status status = find_start(context, context->table.valid_count, &start);

    context->found = status == FKV_OK && start.found;
    if (!context->found) {
        return status;
    }
    return join_chain(context, &start);
}

/* Starts a recovery walk in context: the table is empty, no operation is queued, and the queue is
 * the store's transaction buffer. Every walk starts here, so no walk runs with an unset queue. */
static void scan_context_start(struct scan_context *context, struct fkv_store *store)
{
    *context = (struct scan_context){.store = store, .pending = store->operations};
}

/* Reads the walk of anchor into context and recovers the live chain from it. */
static enum fkv_status recover_from_walk(const struct fkv_store *store,
                                         const struct fkv_anchor *anchor,
                                         struct scan_context *context)
{
    const enum fkv_status status = sector_table_read_walk(store, anchor, &context->table);

    if (status != FKV_OK) {
        return status;
    }
    return recover_live_chain(context);
}

/* Recovers from the newest valid anchor, and when its walk holds no acknowledged snapshot, from the
 * previous valid anchor. context is left with found clear when neither walk holds one. */
static enum fkv_status recover_from_anchors(struct fkv_store *store,
                                            const struct anchor_scan *anchors,
                                            struct scan_context *context)
{
    enum fkv_status status = recover_from_walk(store, &anchors->newest, context);

    if (status == FKV_OK && !context->found && anchors->previous_found) {
        scan_context_start(context, store);
        status = recover_from_walk(store, &anchors->previous, context);
    }
    return status;
}

/* Recovers from every data sector, for flash without a usable anchor. The next sequence number
 * follows the largest valid sector number, so no number is assigned twice. */
static enum fkv_status recover_full_scan(struct fkv_store *store, struct scan_context *context)
{
    enum fkv_status status = sector_table_read(store, &context->table);

    if (status != FKV_OK || context->table.valid_count == 0U) {
        return status;
    }
    store->next_sequence = fkv_next_number(
        context->table.headers[context->table.order[context->table.valid_count - 1U]].sequence);
    return recover_live_chain(context);
}

/* Returns the first sequence number that a store opened on an anchor may assign: the anchored
 * number plus the span plus one, or FKV_NUMBER_EXHAUSTED when that is above UINT32_MAX. */
static uint32_t first_number_after(uint32_t anchored_sequence, size_t span)
{
    uint64_t first = (uint64_t)anchored_sequence + (uint64_t)span + 1U;

    return first > UINT32_MAX ? FKV_NUMBER_EXHAUSTED : (uint32_t)first;
}

/* Reports whether one of the walks that the open makes from the anchors starts at the initial
 * anchor, sequence 0, which names the empty state. The walk from the newest anchor is always made,
 * and the walk from the previous one only when the newest walk reaches no snapshot. */
static bool walks_reach_the_initial_anchor(const struct anchor_scan *anchors)
{
    return anchors->newest.sequence == 0U ||
           (anchors->previous_found && anchors->previous.sequence == 0U);
}

enum fkv_status recovery_run(struct fkv_store *store)
{
    struct anchor_scan anchors;
    struct scan_context context;
    enum fkv_status status = anchor_log_scan(store, &anchors);
    bool settled = false;

    scan_context_start(&context, store);
    if (status != FKV_OK) {
        return status;
    }
    store->anchor_sector = anchors.newest_sector;
    store->newest_anchor_in_active = anchors.newest_found;
    /* The slot after the last used one may hold a program that was cut, so the next anchor skips
     * it. */
    store->anchor_slots_used = anchors.used[anchors.newest_sector] + 1U;
    if (anchors.newest_found) {
        store->anchored_sequence = anchors.newest.sequence;
    }
    if (anchors.newest_found) {
        status = recover_from_anchors(store, &anchors, &context);
        settled = status == FKV_OK && (context.found || walks_reach_the_initial_anchor(&anchors));
    }
    if (status == FKV_OK && !settled) {
        scan_context_start(&context, store);
        status = recover_full_scan(store, &context);
    }
    if (status == FKV_OK && settled) {
        store->next_sequence = first_number_after(anchors.newest.sequence,
                                                  sector_allocation_sequence_span(&store->port));
    }
    if (status == FKV_OK && context.table.valid_count > 0U) {
        store->next_transaction = fkv_next_number(context.largest_transaction);
    }
    return status;
}
