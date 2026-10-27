#ifndef FLASHKV_SRC_SECTOR_ALLOCATION_H
#define FLASHKV_SRC_SECTOR_ALLOCATION_H

#include <stdbool.h>
#include <stddef.h>

#include "flashkv/flashkv.h"

/* The choice of sectors: the data pool and the anchor sectors, what one sector of a geometry must
 * hold, its reserve and chain limit, the sequence span of the anchors, and the next sector that a
 * store allocates. */

/* Returns the number of data sectors of port: its sectors less the anchor sectors, or 0 when it has
 * no more sectors than anchor sectors. */
size_t sector_allocation_data_sector_count(const struct fkv_flash_port *port);

/* Reports whether a full snapshot and the largest transaction each fit in one sector of port
 * together with the sector header. */
bool sector_allocation_holds_the_largest_writes(const struct fkv_flash_port *port);

/* Returns the reserve of port: 1 when a full snapshot and the largest transaction fit together in
 * one sector with its header, 2 otherwise. It is the most sectors that a new chain holds while the
 * commit of its snapshot is its last valid record. */
size_t sector_allocation_reserve(const struct fkv_flash_port *port);

/* Returns the chain limit of port: the least of FKV_MAX_CHAIN_SECTORS, the data sector count D
 * minus 1 minus the reserve, and ceil(D / 2) minus 1, which keeps D above twice the limit. The
 * limit is 0 when D is not above the reserve. A write that needs a sector when the chain has this
 * many compacts it first. */
size_t sector_allocation_chain_limit(const struct fkv_flash_port *port);

/* Returns the number of sequence numbers that a store may assign above the number of its newest
 * valid anchor: twice the chain limit plus 2, capped at the data sector count minus 1. A write that
 * would assign a number above that span closes the store instead. */
size_t sector_allocation_sequence_span(const struct fkv_flash_port *port);

/* Returns the number of sectors in the live chain of store. */
size_t sector_allocation_chain_length(const struct fkv_store *store);

/* Returns the first data sector after the most recently allocated one, in cyclic order, that is not
 * in the live chain and not failed, or the data sector count when there is none. */
size_t sector_allocation_next_free(const struct fkv_store *store);

#endif
