#include "worst_case_cost.h"

#include "anchor.h"
#include "format.h"
#include "sector_allocation.h"

/* A record slot is read with at most two calls: its record header, then the rest of the record. */
#define FKV_READS_PER_SLOT 2U
/* A write or a close appends at most two anchors: the reservation anchor before its snapshot and
 * the anchor of that snapshot. An open appends one, the anchor of its own snapshot, since its
 * numbers start above the span of the newest anchor. A call switches the active anchor sector at
 * most once for a full sector, which erases one anchor sector. An open whose anchor does not read
 * back also switches the anchor sector and appends that anchor once more. */
#define FKV_ANCHORS_PER_WRITE 2U
#define FKV_ANCHORS_PER_OPEN  1U
#define FKV_SWITCHES_PER_CALL 1U
/* An open walks from the newest valid anchor and, when that walk reaches no acknowledged snapshot,
 * from the previous one. */
#define FKV_WALKS_PER_OPEN 2U

/* The slots of one geometry, each rounded up to the program unit. */
struct slot_sizes {
    size_t header;
    size_t put;
    size_t commit;
    size_t seal;
    size_t anchor;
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
        .seal = slot_bytes(port, fkv_record_size_bytes(0U, 0U)),
        .anchor = slot_bytes(port, FKV_ANCHOR_RECORD_BYTES)};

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

/* Adds the programs of anchor_count anchors, the read-back of each, and the anchor sector switch
 * that one call can make. */
static void add_anchors(const struct slot_sizes *sizes, size_t anchor_count,
                        struct fkv_operation_cost *cost)
{
    cost->erase_count += FKV_SWITCHES_PER_CALL;
    cost->program_count += anchor_count;
    cost->program_bytes += anchor_count * sizes->anchor;
    cost->read_count += anchor_count;
    cost->read_bytes += anchor_count * sizes->anchor;
}

/* Adds the switch and the second append of an open whose anchor does not read back: one erase, one
 * anchor program and its read-back. */
static void add_read_back_switch(const struct slot_sizes *sizes, struct fkv_operation_cost *cost)
{
    cost->erase_count += 1U;
    cost->program_count += 1U;
    cost->program_bytes += sizes->anchor;
    cost->read_count += 1U;
    cost->read_bytes += sizes->anchor;
}

/* Adds the reads of sector_count data sectors, each read once: its header, then every record slot
 * from the first to the end of the sector, at most one slot per seal slot of the sector. */
static void add_sector_reads(const struct fkv_flash_port *port, const struct slot_sizes *sizes,
                             size_t sector_count, struct fkv_operation_cost *cost)
{
    size_t record_area_bytes = port->sector_size_bytes - sizes->header;
    size_t slots_per_sector = (record_area_bytes + sizes->seal - 1U) / sizes->seal;

    cost->read_count += sector_count * (1U + (FKV_READS_PER_SLOT * slots_per_sector));
    cost->read_bytes += sector_count * (FKV_SECTOR_HEADER_BYTES + record_area_bytes);
}

/* Adds the reads of the walks of an open. A walk reads at most the sectors numbered from its anchor
 * to the anchor plus the sequence span, span + 1 sectors, each once. */
static void add_walk_reads(const struct fkv_flash_port *port, const struct slot_sizes *sizes,
                           struct fkv_operation_cost *cost)
{
    add_sector_reads(port, sizes, FKV_WALKS_PER_OPEN * (sector_allocation_sequence_span(port) + 1U),
                     cost);
}

/* Adds the reads of the two anchor sectors at open: every anchor slot once. */
static void add_anchor_reads(const struct fkv_flash_port *port, const struct slot_sizes *sizes,
                             struct fkv_operation_cost *cost)
{
    size_t slots_per_sector = port->sector_size_bytes / sizes->anchor;

    cost->read_count += FKV_ANCHOR_SECTOR_COUNT * slots_per_sector;
    cost->read_bytes += FKV_ANCHOR_SECTOR_COUNT * slots_per_sector * sizes->anchor;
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
    add_anchors(&sizes, FKV_ANCHORS_PER_WRITE, &cost_out->write);

    cost_out->close = no_cost;
    add_sectors(&sizes, reserve, &cost_out->close);
    add_transaction(&sizes, FKV_MAX_KEYS, &cost_out->close);
    cost_out->close.program_count += 1U;
    cost_out->close.program_bytes += sizes.seal;
    add_anchors(&sizes, FKV_ANCHORS_PER_WRITE, &cost_out->close);

    cost_out->open = no_cost;
    add_sectors(&sizes, 1U, &cost_out->open);
    add_transaction(&sizes, FKV_MAX_KEYS, &cost_out->open);
    add_anchor_reads(port, &sizes, &cost_out->open);
    add_walk_reads(port, &sizes, &cost_out->open);
    add_anchors(&sizes, FKV_ANCHORS_PER_OPEN, &cost_out->open);
    add_read_back_switch(&sizes, &cost_out->open);

    cost_out->open_any_content = cost_out->open;
    add_sector_reads(port, &sizes, sector_allocation_data_sector_count(port),
                     &cost_out->open_any_content);
}
