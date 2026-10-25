#ifndef FLASHKV_SRC_RECOVERY_H
#define FLASHKV_SRC_RECOVERY_H

#include "flashkv/flashkv.h"

/* Rebuilds the state of a store from the flash behind its port: the live entries, the sectors of
 * the live chain, and the next sequence and transaction numbers. The open reads the two anchor
 * sectors and walks from the newest valid anchor, falling back to the previous one; a torn anchor
 * slot, or a walk with no acknowledged snapshot, makes it scan every data sector. Flash without a
 * valid sector header gives an empty store. Only reads flash. Sets snapshot_needed_out when the
 * live chain is not empty and does not end cleanly with a seal; open must then write a snapshot
 * before it returns. Returns FLASH_ERROR when a read fails, and CAPACITY when the recovered state
 * holds more keys than FKV_MAX_KEYS. */
FKV_WARN_UNUSED_RESULT enum fkv_status recovery_run(struct fkv_store *store,
                                                    bool *snapshot_needed_out);

#endif
