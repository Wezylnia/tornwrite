#include "store_lock.h"

#include <stddef.h>

void store_lock_acquire(const struct fkv_store *store)
{
    if (store->lock.acquire != NULL) {
        store->lock.acquire(store->lock.context);
    }
}

void store_lock_release(const struct fkv_store *store)
{
    if (store->lock.release != NULL) {
        store->lock.release(store->lock.context);
    }
}

void store_set_open(struct fkv_store *store, bool open)
{
    store_lock_acquire(store);
    store->open = open;
    store_lock_release(store);
}
