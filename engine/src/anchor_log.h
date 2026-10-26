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
 * is not erased, in each anchor sector. */
struct anchor_scan {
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
 * active anchor sector is full, a sector is erased first: the other one when the active sector
 * holds the newest valid anchor, and the active one otherwise. The append succeeds only when the
 * slot reads back as the anchor programmed into it: then the anchored sequence is sequence. On a
 * failed erase, a failed program, or a slot that does not read back, FLASH_ERROR is returned; the
 * slot of such a program counts as used. The store is not closed. */
FKV_WARN_UNUSED_RESULT enum fkv_status anchor_log_append(struct fkv_store *store, uint32_t sequence,
                                                         size_t data_sector);

/* Appends the first anchor after the scan of an open, as anchor_log_append does. The slot it takes
 * may hold the anchor of an earlier open that a cut left unstable, which reads as erased, since
 * that open also wrote its anchor after a skipped slot. When the slot reads back other bytes than
 * the anchor, the active anchor sector is switched as for a full sector, and the anchor is appended
 * once more to the first slot of the erased sector. A failed read-back call does not switch.
 * Returns the statuses of anchor_log_append; FLASH_ERROR when the second slot does not read back
 * either. */
FKV_WARN_UNUSED_RESULT enum fkv_status
anchor_log_append_after_scan(struct fkv_store *store, uint32_t sequence, size_t data_sector);

#endif
