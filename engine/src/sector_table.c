#include "sector_table.h"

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
    table->order[position] = sector;
    table->valid_count += 1U;
}

enum fkv_status sector_table_read(const struct fkv_store *store, struct sector_table *table)
{
    uint8_t header_bytes[FKV_SECTOR_HEADER_BYTES];

    static const struct sector_table empty_table = {.valid_count = 0U};

    *table = empty_table;
    for (size_t sector = 0U; sector < store->port.sector_count; ++sector) {
        enum fkv_status status = read_header(store, sector, header_bytes);

        if (status != FKV_OK) {
            return status;
        }
        table->valid[sector] =
            fkv_sector_header_parse(header_bytes, &table->headers[sector]) == FKV_SECTOR_VALID;
        if (table->valid[sector]) {
            insert_sorted(table, sector);
        }
    }
    return FKV_OK;
}
