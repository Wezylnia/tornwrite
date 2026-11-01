#ifndef FLASHKV_SRC_SECTOR_TABLE_H
#define FLASHKV_SRC_SECTOR_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "anchor.h"
#include "flashkv/flashkv.h"
#include "format.h"

/* The data sectors of a flash as their headers show them. Recovery and format read the table, so a
 * sector has one classification. */
struct sector_table {
    bool valid[FKV_MAX_SECTORS];
    struct fkv_sector_header headers[FKV_MAX_SECTORS];
    /* Indexes of the valid sectors in ascending order of (sequence, index). A sector index fits a
     * byte, since the sector count is at most FKV_MAX_SECTORS. */
    uint8_t order[FKV_MAX_SECTORS];
    size_t valid_count;
};

_Static_assert(FKV_MAX_SECTORS <= UINT8_MAX, "sector indexes of the table fit a byte");

/* Reads the header of every data sector of the store's port once and fills table. A sector whose
 * header is not valid is marked invalid. Returns FLASH_ERROR when a read fails, and leaves table
 * with the sectors read so far. */
FKV_WARN_UNUSED_RESULT enum fkv_status sector_table_read(const struct fkv_store *store,
                                                         struct sector_table *table);

/* Reads the walk that anchor starts. The walk visits the data sectors from anchor->sector_index on,
 * in cyclic order, and takes each sector whose header is valid and joins the walk: the first sector
 * must be a snapshot numbered anchor->sequence or anchor->sequence + 1, and each later sector must
 * be numbered one more than the sector before it. The walk stops at the first sector that does not
 * join, and before a sector that would have to be numbered above anchor->sequence plus the sequence
 * span: it reads at most span + 1 headers. Fills table with the sectors of the walk in that order.
 * Returns FLASH_ERROR when a read fails. */
FKV_WARN_UNUSED_RESULT enum fkv_status sector_table_read_walk(const struct fkv_store *store,
                                                              const struct fkv_anchor *anchor,
                                                              struct sector_table *table);

#endif
