#ifndef FLASHKV_SRC_SECTOR_TABLE_H
#define FLASHKV_SRC_SECTOR_TABLE_H

#include <stdbool.h>
#include <stddef.h>

#include "flashkv/flashkv.h"
#include "format.h"

/* The sectors of a flash as their headers show them. Recovery and format both read the table, so a
 * sector has one classification. */
struct sector_table {
    bool valid[FKV_MAX_SECTORS];
    struct fkv_sector_header headers[FKV_MAX_SECTORS];
    /* Indexes of the valid sectors in ascending order of (sequence, index). */
    size_t order[FKV_MAX_SECTORS];
    size_t valid_count;
};

/* Reads the header of every sector of the store's port once and fills table. A sector whose header
 * is not valid is marked invalid. Returns FLASH_ERROR when a read fails, and leaves table with the
 * sectors read so far. */
FKV_WARN_UNUSED_RESULT enum fkv_status sector_table_read(const struct fkv_store *store,
                                                         struct sector_table *table);

#endif
