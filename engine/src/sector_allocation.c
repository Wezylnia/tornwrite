#include "sector_allocation.h"

#include "anchor.h"
#include "format.h"

static size_t unit_bytes(const struct fkv_flash_port *port, size_t length_bytes)
{
    return fkv_round_up(length_bytes, port->program_unit_bytes);
}

/* The records of a full snapshot: FKV_MAX_KEYS puts of the longest key and value, and a commit. */
static size_t full_snapshot_record_bytes(const struct fkv_flash_port *port)
{
    return (FKV_MAX_KEYS *
            unit_bytes(port, fkv_record_size_bytes(FKV_MAX_KEY_BYTES, FKV_MAX_VALUE_BYTES))) +
           unit_bytes(port, fkv_record_size_bytes(0U, FKV_COMMIT_VALUE_BYTES));
}

/* The records of the largest transaction: FKV_MAX_TRANSACTION_OPERATIONS puts of the longest key
 * and value, and a commit. */
static size_t largest_transaction_record_bytes(const struct fkv_flash_port *port)
{
    return (FKV_MAX_TRANSACTION_OPERATIONS *
            unit_bytes(port, fkv_record_size_bytes(FKV_MAX_KEY_BYTES, FKV_MAX_VALUE_BYTES))) +
           unit_bytes(port, fkv_record_size_bytes(0U, FKV_COMMIT_VALUE_BYTES));
}

size_t sector_allocation_data_sector_count(const struct fkv_flash_port *port)
{
    return port->sector_count > FKV_ANCHOR_SECTOR_COUNT
               ? port->sector_count - FKV_ANCHOR_SECTOR_COUNT
               : 0U;
}

bool sector_allocation_holds_the_largest_writes(const struct fkv_flash_port *port)
{
    size_t header = unit_bytes(port, FKV_SECTOR_HEADER_BYTES);

    return header + full_snapshot_record_bytes(port) <= port->sector_size_bytes &&
           header + largest_transaction_record_bytes(port) <= port->sector_size_bytes;
}

size_t sector_allocation_reserve(const struct fkv_flash_port *port)
{
    size_t together = unit_bytes(port, FKV_SECTOR_HEADER_BYTES) + full_snapshot_record_bytes(port) +
                      largest_transaction_record_bytes(port);

    return together <= port->sector_size_bytes ? 1U : 2U;
}

size_t sector_allocation_chain_limit(const struct fkv_flash_port *port)
{
    size_t reserve = sector_allocation_reserve(port);
    size_t data_sectors = sector_allocation_data_sector_count(port);
    size_t room = data_sectors > reserve ? data_sectors - 1U - reserve : 0U;
    size_t half = data_sectors > 0U ? ((data_sectors + 1U) / 2U) - 1U : 0U;
    size_t limit = room < FKV_MAX_CHAIN_SECTORS ? room : FKV_MAX_CHAIN_SECTORS;

    return limit < half ? limit : half;
}

size_t sector_allocation_sequence_span(const struct fkv_flash_port *port)
{
    const size_t uncapped = (2U * sector_allocation_chain_limit(port)) + 2U;
    const size_t cap = sector_allocation_data_sector_count(port) - 1U;

    return uncapped < cap ? uncapped : cap;
}

size_t sector_allocation_chain_length(const struct fkv_store *store)
{
    size_t length = 0U;

    for (size_t sector = 0U; sector < store->port.sector_count; ++sector) {
        length += store->sector_in_chain[sector] ? 1U : 0U;
    }
    return length;
}

size_t sector_allocation_next_free(const struct fkv_store *store)
{
    size_t count = sector_allocation_data_sector_count(&store->port);

    for (size_t step = 1U; step <= count; ++step) {
        size_t sector = (store->last_allocated_sector + step) % count;

        if (!store->sector_in_chain[sector] && !store->sector_failed[sector]) {
            return sector;
        }
    }
    return count;
}
