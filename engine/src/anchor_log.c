#include "anchor_log.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "codec.h"
#include "format.h"
#include "sector_allocation.h"

/* Program units are at most this long, so every slot buffer has a fixed size. */
#define FKV_ANCHOR_SLOT_MAX_BYTES 32U

static size_t anchor_slot_bytes(const struct fkv_flash_port *port)
{
    return fkv_round_up(FKV_ANCHOR_RECORD_BYTES, port->program_unit_bytes);
}

static size_t slots_per_sector(const struct fkv_flash_port *port)
{
    return port->sector_size_bytes / anchor_slot_bytes(port);
}

/* Returns the flash sector of the anchor sector with the given ordinal: the two sectors after the
 * data pool. */
static size_t flash_sector(const struct fkv_store *store, size_t anchor_sector)
{
    return sector_allocation_data_sector_count(&store->port) + anchor_sector;
}

static size_t slot_address(const struct fkv_store *store, size_t anchor_sector, size_t slot)
{
    return (flash_sector(store, anchor_sector) * store->port.sector_size_bytes) +
           (slot * anchor_slot_bytes(&store->port));
}

static enum fkv_status read_anchor_slot(const struct fkv_store *store, size_t anchor_sector,
                                        size_t slot, uint8_t *bytes)
{
    if (store->port.read(store->port.context, slot_address(store, anchor_sector, slot), bytes,
                         anchor_slot_bytes(&store->port)) != FKV_PORT_OK) {
        return FKV_FLASH_ERROR;
    }
    return FKV_OK;
}

/* Keeps the two valid anchors with the largest sequence numbers. */
static void note_valid(struct anchor_scan *scan, size_t anchor_sector,
                       const struct fkv_anchor *anchor)
{
    if (!scan->newest_found || anchor->sequence > scan->newest.sequence) {
        if (scan->newest_found) {
            scan->previous = scan->newest;
            scan->previous_found = true;
        }
        scan->newest = *anchor;
        scan->newest_sector = anchor_sector;
        scan->newest_found = true;
    } else {
        if (!scan->previous_found || anchor->sequence > scan->previous.sequence) {
            scan->previous = *anchor;
            scan->previous_found = true;
        }
    }
}

/* Reads every slot of one anchor sector and keeps its valid anchors in scan. It sets the used count
 * of the sector; a slot that is neither erased nor valid counts as used and is not kept. */
static enum fkv_status scan_anchor_sector(const struct fkv_store *store, size_t anchor_sector,
                                          struct anchor_scan *scan)
{
    const size_t data_sectors = sector_allocation_data_sector_count(&store->port);
    const size_t capacity = slots_per_sector(&store->port);
    uint8_t bytes[FKV_ANCHOR_SLOT_MAX_BYTES];

    scan->used[anchor_sector] = 0U;
    for (size_t slot = 0U; slot < capacity; ++slot) {
        struct fkv_anchor anchor = {0U, 0U};
        enum fkv_status status = read_anchor_slot(store, anchor_sector, slot, bytes);
        enum fkv_slot_class slot_class = FKV_SLOT_EMPTY;

        if (status != FKV_OK) {
            return status;
        }
        slot_class = fkv_anchor_parse(bytes, data_sectors, &anchor);
        if (slot_class == FKV_SLOT_EMPTY) {
            continue;
        }
        scan->used[anchor_sector] = slot + 1U;
        if (slot_class != FKV_SLOT_TORN) {
            note_valid(scan, anchor_sector, &anchor);
        }
    }
    return FKV_OK;
}

/* Reads every slot of both anchor sectors and fills scan. Returns FLASH_ERROR when a read fails. */
enum fkv_status anchor_log_scan(const struct fkv_store *store, struct anchor_scan *scan)
{
    enum fkv_status status = FKV_OK;

    scan->newest_found = false;
    scan->previous_found = false;
    scan->newest_sector = 0U;
    for (size_t sector = 0U; status == FKV_OK && sector < FKV_ANCHOR_SECTOR_COUNT; ++sector) {
        status = scan_anchor_sector(store, sector, scan);
    }
    return status;
}

/* Prepares the next anchor sector for an append. When the active anchor sector holds the newest
 * valid anchor, the other sector is erased and becomes the active one. Otherwise the active sector
 * holds no valid anchor, and it is erased in place. Either way no valid anchor is erased. */
static enum fkv_status switch_anchor_sector(struct fkv_store *store)
{
    const size_t other = FKV_ANCHOR_SECTOR_COUNT - 1U - store->anchor_sector;
    const size_t target = store->newest_anchor_in_active ? other : store->anchor_sector;

    if (store->port.erase(store->port.context, flash_sector(store, target)) != FKV_PORT_OK) {
        return FKV_FLASH_ERROR;
    }
    if (store->newest_anchor_in_active) {
        store->anchor_sector = other;
        store->newest_anchor_in_active = false;
    }
    store->anchor_slots_used = 0U;
    return FKV_OK;
}

/* Reads the slot of the active anchor sector back and sets matches_out when it holds the bytes that
 * were programmed into it. Returns FLASH_ERROR, leaving matches_out unchanged, when the read fails.
 */
static enum fkv_status read_back_slot(const struct fkv_store *store, size_t slot,
                                      const uint8_t *expected, bool *matches_out)
{
    uint8_t read_bytes[FKV_ANCHOR_SLOT_MAX_BYTES];
    const size_t length_bytes = anchor_slot_bytes(&store->port);
    bool matches = true;

    if (read_anchor_slot(store, store->anchor_sector, slot, read_bytes) != FKV_OK) {
        return FKV_FLASH_ERROR;
    }
    for (size_t index = 0U; index < length_bytes; ++index) {
        if (read_bytes[index] != expected[index]) {
            matches = false;
        }
    }
    *matches_out = matches;
    return FKV_OK;
}

/* Appends anchor to the next slot of the active anchor sector, switching a full sector first, and
 * reads the slot back. Sets read_back_failed_out when the program and the read return OK and the
 * slot holds other bytes, and clears it otherwise. */
static enum fkv_status append_slot(struct fkv_store *store, const struct fkv_anchor *anchor,
                                   bool *read_back_failed_out)
{
    uint8_t bytes[FKV_ANCHOR_SLOT_MAX_BYTES];
    size_t slot = 0U;
    size_t address = 0U;
    bool matches = false;

    *read_back_failed_out = false;
    if (store->anchor_slots_used >= slots_per_sector(&store->port)) {
        const enum fkv_status status = switch_anchor_sector(store);
        if (status != FKV_OK) {
            return status;
        }
    }
    fkv_fill_bytes(bytes, FKV_ERASED_BYTE, sizeof(bytes));
    fkv_anchor_encode(anchor, bytes);
    slot = store->anchor_slots_used;
    address = slot_address(store, store->anchor_sector, slot);
    store->anchor_slots_used += 1U;
    if (store->port.program(store->port.context, address, bytes, anchor_slot_bytes(&store->port)) !=
        FKV_PORT_OK) {
        return FKV_FLASH_ERROR;
    }
    if (read_back_slot(store, slot, bytes, &matches) != FKV_OK) {
        return FKV_FLASH_ERROR;
    }
    if (!matches) {
        *read_back_failed_out = true;
        return FKV_FLASH_ERROR;
    }
    store->anchored_sequence = anchor->sequence;
    store->newest_anchor_in_active = true;
    return FKV_OK;
}

enum fkv_status anchor_log_append(struct fkv_store *store, uint32_t sequence, size_t data_sector)
{
    const struct fkv_anchor anchor = {.sequence = sequence, .sector_index = (uint32_t)data_sector};
    bool read_back_failed = false;

    return append_slot(store, &anchor, &read_back_failed);
}

enum fkv_status anchor_log_append_after_scan(struct fkv_store *store, uint32_t sequence,
                                             size_t data_sector)
{
    const struct fkv_anchor anchor = {.sequence = sequence, .sector_index = (uint32_t)data_sector};
    bool read_back_failed = false;
    enum fkv_status status = append_slot(store, &anchor, &read_back_failed);

    if (status != FKV_OK && read_back_failed) {
        status = switch_anchor_sector(store);
        if (status == FKV_OK) {
            status = append_slot(store, &anchor, &read_back_failed);
        }
    }
    return status;
}
