#ifndef FLASHKV_SRC_STORE_LOG_H
#define FLASHKV_SRC_STORE_LOG_H

#include <stddef.h>

#include "flashkv/flashkv.h"
#include "format.h"

/* Writes to the flash log of a store: sector allocation, records, transactions, snapshots and the
 * closing seal. A data sector whose erase or program fails is marked failed for the session and the
 * write is redone in another sector; when no sector is left, the function returns FLASH_ERROR and
 * closes the store. */

/* Erases the sector at sector_index through the port, and closes the store when the erase fails. */
FKV_WARN_UNUSED_RESULT enum fkv_status store_log_erase_sector(struct fkv_store *store,
                                                              size_t sector_index);

/* Writes a snapshot of the live entries into a new sector, anchors it, and starts the session: the
 * snapshot's sector becomes the whole live chain. This is the snapshot of an open, so a failed
 * anchor closes the store. Returns NO_SPACE, writing nothing, when no sector is free. When the
 * sequence or the transaction numbers are used up, writes nothing, leaves the session unstarted and
 * returns OK. */
FKV_WARN_UNUSED_RESULT enum fkv_status store_log_write_snapshot(struct fkv_store *store);

/* Marks every sector as outside the live chain. */
void store_log_clear_sector_marks(struct fkv_store *store);

/* Writes the operations of a transaction, packed into operations records, and the commit that
 * counts them. The first write after a format, which starts no session, writes the snapshot before
 * them, and a write that needs a sector when the chain is at its limit compacts it first. Returns
 * NO_SPACE, writing nothing, when the transaction numbers do not cover the snapshot and the
 * transaction. operations must hold the keys and values to write. */
FKV_WARN_UNUSED_RESULT enum fkv_status
store_log_write_transaction(struct fkv_store *store, const struct fkv_operation *operations,
                            size_t operation_count);

/* Writes the seal that closes a session: a seal record after the last record, in the active sector
 * or in a new sector when the active one has no room, compacting first when the chain is at its
 * limit. The seal carries the number of the last committed transaction. Returns NO_SPACE, writing
 * nothing, when that compaction finds no transaction number left. */
FKV_WARN_UNUSED_RESULT enum fkv_status store_log_write_seal(struct fkv_store *store);

#endif
