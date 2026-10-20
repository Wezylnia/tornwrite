#include "recovery.h"

#include <stddef.h>
#include <string.h>

#include "codec.h"
#include "entries.h"
#include "format.h"

/* Operations held until the commit of their transaction is read. A snapshot holds up to
 * FKV_MAX_KEYS puts; any other transaction holds up to FKV_MAX_TRANSACTION_OPERATIONS operations.
 */
#define FKV_PENDING_CAPACITY                                                                       \
    (FKV_MAX_KEYS > FKV_MAX_TRANSACTION_OPERATIONS ? FKV_MAX_KEYS : FKV_MAX_TRANSACTION_OPERATIONS)
/* The largest record: a put of the longest key and value. */
#define FKV_MAX_RECORD_BYTES (FKV_RECORD_HEADER_BYTES + FKV_MAX_KEY_BYTES + FKV_MAX_VALUE_BYTES)

/* The sectors of the flash and what recovery has read so far: the operations of the open
 * transaction and the largest transaction number. */
struct scan_context {
    struct fkv_store *store;
    bool valid[FKV_MAX_SECTORS];
    struct fkv_sector_header headers[FKV_MAX_SECTORS];
    /* Indexes of the valid sectors in ascending order of (sequence, index). */
    size_t order[FKV_MAX_SECTORS];
    size_t valid_count;
    struct fkv_operation pending[FKV_PENDING_CAPACITY];
    size_t pending_count;
    uint32_t pending_transaction;
    uint32_t largest_transaction;
};

/* How a sector is read. A candidate starting sector applies nothing until its first commit shows
 * whether its snapshot is acknowledged. */
struct sector_scan {
    bool apply;
    bool undecided;
    bool accepted;
};

static enum fkv_status read_flash(const struct fkv_store *store, size_t address_bytes,
                                  uint8_t *buffer, size_t length_bytes)
{
    if (store->port.read(store->port.context, address_bytes, buffer, length_bytes) != FKV_PORT_OK) {
        return FKV_FLASH_ERROR;
    }
    return FKV_OK;
}

/* Reports whether sector left comes before sector right in ascending (sequence, index) order. */
static bool sector_precedes(const struct scan_context *context, size_t left, size_t right)
{
    uint32_t left_sequence = context->headers[left].sequence;
    uint32_t right_sequence = context->headers[right].sequence;

    return left_sequence < right_sequence || (left_sequence == right_sequence && left < right);
}

static void insert_sorted(struct scan_context *context, size_t sector)
{
    size_t position = context->valid_count;

    while (position > 0U && sector_precedes(context, sector, context->order[position - 1U])) {
        context->order[position] = context->order[position - 1U];
        --position;
    }
    context->order[position] = sector;
    context->valid_count += 1U;
}

/* Reads the header of every sector once, and records the valid sectors in ascending order. */
static enum fkv_status classify_sectors(struct scan_context *context)
{
    uint8_t header_bytes[FKV_SECTOR_HEADER_BYTES];
    size_t sector_bytes = context->store->port.sector_size_bytes;

    for (size_t sector = 0U; sector < context->store->port.sector_count; ++sector) {
        enum fkv_status status =
            read_flash(context->store, sector * sector_bytes, header_bytes, sizeof(header_bytes));

        if (status != FKV_OK) {
            return status;
        }
        context->valid[sector] =
            fkv_sector_header_parse(header_bytes, &context->headers[sector]) == FKV_SECTOR_VALID;
        if (context->valid[sector]) {
            insert_sorted(context, sector);
        }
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
                        slot + FKV_RECORD_HEADER_BYTES, extent_bytes - FKV_RECORD_HEADER_BYTES);
    if (status == FKV_OK) {
        *class_out = fkv_record_parse(slot, extent_bytes, record_out);
    }
    return status;
}

/* Queues a put or delete. The record is copied, because the slot buffer is reused by the next read.
 * A record of another transaction discards the queued operations first. */
static enum fkv_status queue_operation(struct scan_context *context,
                                       const struct fkv_record *record)
{
    struct fkv_operation *operation = NULL;

    if (context->pending_count > 0U && context->pending_transaction != record->transaction) {
        context->pending_count = 0U;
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
    memcpy(operation->key, record->key, record->key_length);
    operation->value_length = record->value_length;
    if (record->value_length > 0U) {
        memcpy(operation->value, record->value, record->value_length);
    }
    context->pending_count += 1U;
    return FKV_OK;
}

static enum fkv_status apply_operation(struct fkv_store *store,
                                       const struct fkv_operation *operation)
{
    bool found = false;

    if (operation->is_delete) {
        entries_remove(store, operation->key, operation->key_length);
        return FKV_OK;
    }
    entries_find(store, operation->key, operation->key_length, &found);
    if (!found && store->entry_count == FKV_MAX_KEYS) {
        return FKV_CAPACITY;
    }
    entries_put(store, operation->key, operation->key_length, operation->value,
                operation->value_length);
    return FKV_OK;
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

    if (scan->undecided) {
        scan->undecided = false;
        scan->accepted = acknowledged;
        scan->apply = acknowledged;
    }
    if (acknowledged && scan->apply && same_transaction) {
        status = apply_pending(context);
    }
    context->pending_count = 0U;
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
        context->pending_count = 0U;
        return FKV_OK;
    }
    return queue_operation(context, record);
}

/* Reads the records of a sector in order, up to its first empty slot, its end, or its first torn
 * record. A candidate reports in accepted_out whether its first transaction is acknowledged. */
static enum fkv_status scan_sector(struct scan_context *context, size_t sector, bool candidate,
                                   bool *accepted_out)
{
    const struct fkv_flash_port *port = &context->store->port;
    struct sector_scan scan = {.apply = !candidate, .undecided = candidate, .accepted = false};
    size_t offset = fkv_round_up(FKV_SECTOR_HEADER_BYTES, port->program_unit_bytes);
    uint8_t slot[FKV_MAX_RECORD_BYTES];
    enum fkv_status status = FKV_OK;

    while (status == FKV_OK && offset < port->sector_size_bytes) {
        struct fkv_record record = {0};
        enum fkv_slot_class slot_class = FKV_SLOT_EMPTY;
        size_t address = (sector * port->sector_size_bytes) + offset;

        status = read_slot(context->store, address, port->sector_size_bytes - offset, slot,
                           &slot_class, &record);
        if (status != FKV_OK || slot_class != FKV_SLOT_VALID) {
            break;
        }
        offset += fkv_round_up(fkv_record_size_bytes(record.key_length, record.value_length),
                               port->program_unit_bytes);
        status = read_record(context, &scan, &record);
    }
    if (candidate) {
        *accepted_out = scan.accepted;
    }
    return status;
}

/* Scans the snapshot sectors from the newest to the oldest. Stores in position_out the position in
 * order of the first one whose snapshot is acknowledged, or the valid count when none is. */
static enum fkv_status find_start(struct scan_context *context, size_t *position_out)
{
    *position_out = context->valid_count;
    for (size_t position = context->valid_count; position > 0U; --position) {
        size_t sector = context->order[position - 1U];
        bool accepted = false;
        enum fkv_status status = FKV_OK;

        if (!context->headers[sector].snapshot) {
            continue;
        }
        status = scan_sector(context, sector, true, &accepted);
        if (status != FKV_OK) {
            return status;
        }
        if (accepted) {
            *position_out = position - 1U;
            return FKV_OK;
        }
    }
    return FKV_OK;
}

enum fkv_status recovery_run(struct fkv_store *store)
{
    struct scan_context context = {.store = store};
    size_t start_position = 0U;
    enum fkv_status status = classify_sectors(&context);

    if (status != FKV_OK || context.valid_count == 0U) {
        return status;
    }
    store->next_sequence = context.headers[context.order[context.valid_count - 1U]].sequence + 1U;
    status = find_start(&context, &start_position);
    if (status != FKV_OK) {
        return status;
    }
    if (start_position == context.valid_count) {
        start_position = 0U;
    }
    store->sector_in_chain[context.order[start_position]] = true;
    for (size_t position = start_position; position < context.valid_count && status == FKV_OK;
         ++position) {
        size_t sector = context.order[position];

        if (!context.headers[sector].snapshot) {
            store->sector_in_chain[sector] = true;
            status = scan_sector(&context, sector, false, NULL);
        }
    }
    if (status == FKV_OK) {
        store->next_transaction = context.largest_transaction + 1U;
    }
    return status;
}
