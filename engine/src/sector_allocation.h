#ifndef FLASHKV_SRC_SECTOR_ALLOCATION_H
#define FLASHKV_SRC_SECTOR_ALLOCATION_H

#include <stdbool.h>
#include <stddef.h>

#include "flashkv/flashkv.h"

/* The choice of sectors: what one sector of a geometry must hold, its reserve and chain limit, and
 * the next sector that a store allocates. */

/* Reports whether a full snapshot and the largest transaction each fit in one sector of port
 * together with the sector header. */
bool sector_allocation_holds_the_largest_writes(const struct fkv_flash_port *port);

/* Returns the reserve of port: 1 when a full snapshot and the largest transaction fit together in
 * one sector with its header, 2 otherwise. It is the most sectors that a new chain holds while the
 * commit of its snapshot is its last valid record. */
size_t sector_allocation_reserve(const struct fkv_flash_port *port);

/* Returns the chain limit of port: the smaller of FKV_MAX_CHAIN_SECTORS and the sector count minus
 * 1 minus the reserve, or 0 when the sector count is not above the reserve. A write that needs a
 * sector when the chain has this many compacts it first. */
size_t sector_allocation_chain_limit(const struct fkv_flash_port *port);

/* Returns the number of sectors in the live chain of store. */
size_t sector_allocation_chain_length(const struct fkv_store *store);

/* Returns the first sector after the most recently allocated one, in cyclic order, that is not in
 * the live chain, not protected and not failed, or the sector count when there is none. */
size_t sector_allocation_next_free(const struct fkv_store *store);

#endif
