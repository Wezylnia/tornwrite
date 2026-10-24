#include "worst_case_cost.h"

#include "format.h"
#include "sector_allocation.h"

/* A record slot is read with at most two calls: its record header, then the rest of the record. */
#define FKV_READS_PER_SLOT 2U

/* The slots of one geometry, each rounded up to the program unit. */
struct slot_sizes {
    size_t header;
    size_t put;
    size_t commit;
    size_t seal;
};

static size_t slot_bytes(const struct fkv_flash_port *port, size_t length_bytes)
{
    return fkv_round_up(length_bytes, port->program_unit_bytes);
}

static struct slot_sizes measure_slots(const struct fkv_flash_port *port)
{
    struct slot_sizes sizes = {
        .header = slot_bytes(port, FKV_SECTOR_HEADER_BYTES),
        .put = slot_bytes(port, fkv_record_size_bytes(FKV_MAX_KEY_BYTES, FKV_MAX_VALUE_BYTES)),
        .commit = slot_bytes(port, fkv_record_size_bytes(0U, FKV_COMMIT_VALUE_BYTES)),
        .seal = slot_bytes(port, fkv_record_size_bytes(0U, 0U))};

    return sizes;
}

/* Adds the erase and the header program of count newly allocated sectors. */
static void add_sectors(const struct slot_sizes *sizes, size_t count,
                        struct fkv_operation_cost *cost)
{
    cost->erase_count += count;
    cost->program_count += count;
    cost->program_bytes += count * sizes->header;
}

/* Adds a transaction of operation_count puts of the longest key and value, and its commit. A
 * snapshot is such a transaction of FKV_MAX_KEYS puts. */
static void add_transaction(const struct slot_sizes *sizes, size_t operation_count,
                            struct fkv_operation_cost *cost)
{
    cost->program_count += operation_count + 1U;
    cost->program_bytes += (operation_count * sizes->put) + sizes->commit;
}

/* Adds the reads of an open: every sector header, and every sector read once from its first record
 * slot to its end, at most one slot per seal slot of the sector. */
static void add_recovery_reads(const struct fkv_flash_port *port, const struct slot_sizes *sizes,
                               struct fkv_operation_cost *cost)
{
    size_t record_area_bytes = port->sector_size_bytes - sizes->header;
    size_t slots_per_sector = (record_area_bytes + sizes->seal - 1U) / sizes->seal;

    cost->read_count += port->sector_count * (1U + (FKV_READS_PER_SLOT * slots_per_sector));
    cost->read_bytes += port->sector_count * (FKV_SECTOR_HEADER_BYTES + record_area_bytes);
}

void worst_case_cost_compute(const struct fkv_flash_port *port, struct fkv_worst_case *cost_out)
{
    static const struct fkv_operation_cost no_cost = {0U, 0U, 0U, 0U, 0U};
    const struct slot_sizes sizes = measure_slots(port);
    size_t reserve = sector_allocation_reserve(port);

    cost_out->write = no_cost;
    add_sectors(&sizes, reserve, &cost_out->write);
    add_transaction(&sizes, FKV_MAX_KEYS, &cost_out->write);
    add_transaction(&sizes, FKV_MAX_TRANSACTION_OPERATIONS, &cost_out->write);

    cost_out->close = no_cost;
    add_sectors(&sizes, reserve, &cost_out->close);
    add_transaction(&sizes, FKV_MAX_KEYS, &cost_out->close);
    cost_out->close.program_count += 1U;
    cost_out->close.program_bytes += sizes.seal;

    cost_out->open = no_cost;
    add_sectors(&sizes, 1U, &cost_out->open);
    add_transaction(&sizes, FKV_MAX_KEYS, &cost_out->open);
    add_recovery_reads(port, &sizes, &cost_out->open);
}
