#ifndef FLASHKV_SRC_RECOVERY_H
#define FLASHKV_SRC_RECOVERY_H

#include "flashkv/flashkv.h"

/* Rebuilds the state of a store from the flash behind its port: the live entries, the sectors of
 * the live chain, and the next sequence and transaction numbers. Flash without a valid sector
 * header gives an empty store. Only reads flash. Sets snapshot_needed_out when the live chain is
 * not empty and does not end cleanly with a seal; open must then write a snapshot before it
 * returns. When the commit of the starting snapshot is the last record of the chain, marks the
 * sectors of the chain that a later open could fall back to as protected. Returns FLASH_ERROR when
 * a read fails, and CAPACITY when the recovered state holds more keys than FKV_MAX_KEYS. */
FKV_WARN_UNUSED_RESULT enum fkv_status recovery_run(struct fkv_store *store,
                                                    bool *snapshot_needed_out);

#endif
