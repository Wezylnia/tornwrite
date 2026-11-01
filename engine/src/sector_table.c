#include "sector_table.h"

#include "sector_allocation.h"

static enum fkv_status read_header(const struct fkv_store *store, size_t sector,
                                   uint8_t *header_bytes)
{
    size_t address_bytes = sector * store->port.sector_size_bytes;

    if (store->port.read(store->port.context, address_bytes, header_bytes,
                         FKV_SECTOR_HEADER_BYTES) != FKV_PORT_OK) {
        return FKV_FLASH_ERROR;
    }
    return FKV_OK;
}

/* Reports whether sector left comes before sector right in ascending (sequence, index) order. */
static bool sector_precedes(const struct sector_table *table, size_t left, size_t right)
{
    uint32_t left_sequence = table->headers[left].sequence;
    uint32_t right_sequence = table->headers[right].sequence;

    return left_sequence < right_sequence || (left_sequence == right_sequence && left < right);
}

/* Inserts a valid sector into the order, keeping the order sorted. */
static void insert_sorted(struct sector_table *table, size_t sector)
{
    size_t position = table->valid_count;

    while (position > 0U && sector_precedes(table, sector, table->order[position - 1U])) {
        table->order[position] = table->order[position - 1U];
        --position;
    }
    table->order[position] = (uint8_t)sector;
    table->valid_count += 1U;
}

enum fkv_status sector_table_read(const struct fkv_store *store, struct sector_table *table)
{
    uint8_t header_bytes[FKV_SECTOR_HEADER_BYTES];

    static const struct sector_table empty_table = {.valid_count = 0U};

    *table = empty_table;
    for (size_t sector = 0U; sector < sector_allocation_data_sector_count(&store->port); ++sector) {
        enum fkv_status status = read_header(store, sector, header_bytes);
        enum fkv_sector_class sector_class = FKV_SECTOR_GARBAGE;

        if (status != FKV_OK) {
            return status;
        }
        sector_class = fkv_sector_header_parse(header_bytes, &table->headers[sector]);
        table->valid[sector] = sector_class == FKV_SECTOR_VALID;
        if (table->valid[sector]) {
            insert_sorted(table, sector);
        }
    }
    return FKV_OK;
}

/* Reports whether the sector of the walk joins it. The first sector must be a valid snapshot
 * numbered as the anchor or one more; each later sector must be numbered as the walk expects. */
static bool walk_sector_joins(const struct fkv_sector_header *header,
                              enum fkv_sector_class sector_class, size_t step,
                              const struct fkv_anchor *anchor, uint32_t expected_sequence)
{
    if (sector_class != FKV_SECTOR_VALID) {
        return false;
    }
    if (step == 0U) {
        return header->snapshot &&
               (header->sequence == anchor->sequence || header->sequence == anchor->sequence + 1U);
    }
    return header->sequence == expected_sequence;
}

enum fkv_status sector_table_read_walk(const struct fkv_store *store,
                                       const struct fkv_anchor *anchor, struct sector_table *table)
{
    const size_t data_sectors = sector_allocation_data_sector_count(&store->port);
    const uint64_t last_sequence =
        (uint64_t)anchor->sequence + sector_allocation_sequence_span(&store->port);
    uint8_t header_bytes[FKV_SECTOR_HEADER_BYTES];
    static const struct sector_table empty_table = {.valid_count = 0U};
    size_t sector = anchor->sector_index;
    uint64_t expected_sequence = anchor->sequence;

    *table = empty_table;
    for (size_t step = 0U; step < data_sectors && expected_sequence <= last_sequence &&
                           expected_sequence <= UINT32_MAX;
         ++step) {
        struct fkv_sector_header header = {0U, false};
        enum fkv_status status = read_header(store, sector, header_bytes);
        enum fkv_sector_class sector_class = FKV_SECTOR_GARBAGE;

        if (status != FKV_OK) {
            return status;
        }
        sector_class = fkv_sector_header_parse(header_bytes, &header);
        const bool joins =
            walk_sector_joins(&header, sector_class, step, anchor, (uint32_t)expected_sequence);
        if (!joins) {
            break;
        }
        table->headers[sector] = header;
        table->valid[sector] = true;
        table->order[table->valid_count] = (uint8_t)sector;
        table->valid_count += 1U;
        expected_sequence = (uint64_t)header.sequence + 1U;
        sector = (sector + 1U) % data_sectors;
    }
    return FKV_OK;
}
