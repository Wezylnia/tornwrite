#ifndef FLASHKV_SRC_STORE_LOCK_H
#define FLASHKV_SRC_STORE_LOCK_H

#include <stdbool.h>

#include "flashkv/flashkv.h"

/* The lock of a store opened with fkv_open_shared. It guards the entry table and the open flag.
 * A store without a lock has a zero lock port, and these functions then call nothing. */

/* Acquires the store's lock when it has one. */
void store_lock_acquire(const struct fkv_store *store);

/* Releases the store's lock when it has one. */
void store_lock_release(const struct fkv_store *store);

/* Sets the open flag under the store's lock. */
void store_set_open(struct fkv_store *store, bool open);

#endif
