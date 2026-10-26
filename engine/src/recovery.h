#ifndef FLASHKV_SRC_RECOVERY_H
#define FLASHKV_SRC_RECOVERY_H

#include "flashkv/flashkv.h"

/* Rebuilds the state of a store from the flash behind its port: the live entries, the sectors of
 * the live chain, and the next sequence and transaction numbers. The open reads the two anchor
 * sectors and walks from the newest valid anchor, falling back to the previous one. It scans every
 * data sector only when no valid anchor exists, or when neither walk reaches an acknowledged
 * snapshot and neither anchor is the initial anchor. Only reads flash. Returns FLASH_ERROR when a
 * read fails, and CAPACITY when the recovered state holds more keys than FKV_MAX_KEYS. */
FKV_WARN_UNUSED_RESULT enum fkv_status recovery_run(struct fkv_store *store);

#endif
