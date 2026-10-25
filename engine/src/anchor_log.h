#ifndef FLASHKV_SRC_ANCHOR_LOG_H
#define FLASHKV_SRC_ANCHOR_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "anchor.h"
#include "flashkv/flashkv.h"

/* The anchor sectors of a store: appending anchors, and scanning them at open. An anchor sector is
 * named by its ordinal: 0 for the first sector after the data pool, 1 for the last sector. */

/* What a scan of the two anchor sectors found. newest is the valid anchor with the largest sequence
 * number, and previous the valid anchor with the next largest. newest_sector is the ordinal of the
 * anchor sector that holds newest. used[] counts the slots up to and including the last slot that
 * is not erased, in each anchor sector. torn is set when a slot is neither erased nor valid. */
struct anchor_scan {
    bool torn;
    bool newest_found;
    bool previous_found;
    struct fkv_anchor newest;
    struct fkv_anchor previous;
    size_t newest_sector;
    size_t used[FKV_ANCHOR_SECTOR_COUNT];
};

/* Reads every slot of both anchor sectors and fills scan. Returns FLASH_ERROR when a read fails. */
FKV_WARN_UNUSED_RESULT enum fkv_status anchor_log_scan(const struct fkv_store *store,
                                                       struct anchor_scan *scan);

/* Appends an anchor that names sequence and data_sector to the active anchor sector. When the
 * active anchor sector is full, the other one is erased first. On success the anchored sequence is
 * sequence and the unanchored flag is clear. On a failed erase or program, the flag is set and
 * FLASH_ERROR is returned; the slot of a failed program counts as used. The store is not closed. */
FKV_WARN_UNUSED_RESULT enum fkv_status anchor_log_append(struct fkv_store *store, uint32_t sequence,
                                                         size_t data_sector);

#endif
