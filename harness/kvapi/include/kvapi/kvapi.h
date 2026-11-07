#ifndef KVAPI_KVAPI_H
#define KVAPI_KVAPI_H

#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#define KV_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define KV_WARN_UNUSED_RESULT
#endif

enum kv_status {
    KV_STATUS_OK = 0,
    KV_STATUS_NOT_FOUND = -1,
    KV_STATUS_INVALID_ARGUMENT = -2,
    KV_STATUS_BUFFER_TOO_SMALL = -3,
    KV_STATUS_NO_SPACE = -4,
    KV_STATUS_IO_ERROR = -5,
    KV_STATUS_NO_MEMORY = -6
};

/* The maintenance operations that some libraries offer beyond put, get and remove. Every member is
 * optional: a NULL member is an operation that the library does not have. The five transaction
 * members are all present or all NULL, and so are the two snapshot members. Every callback returns
 * INVALID_ARGUMENT for a NULL context and IO_ERROR when the library or the flash fails; each
 * callback's other statuses are below.
 *
 * `collect` runs the library's explicit garbage collection. It changes no key or value. It returns
 * NO_SPACE, changing nothing, when the store is full and the library cannot collect.
 *
 * `transaction_begin` opens a transaction, whose operations take effect together at the commit. It
 * returns INVALID_ARGUMENT when a transaction is already open, and so do the other transaction
 * callbacks when none is open. While a transaction is open, `put`, `remove` and `reopen` are not
 * called.
 *
 * `transaction_put` queues the replacement of one key; nothing is written before the commit. It
 * returns INVALID_ARGUMENT for the arguments that `put` refuses, and NO_SPACE when the transaction
 * cannot hold another operation.
 *
 * `transaction_remove` queues the deletion of one key. It returns INVALID_ARGUMENT for the
 * arguments that `remove` refuses, and NOT_FOUND, queueing nothing, when the key is absent at this
 * point of the transaction, counting the operations queued before it. The transaction stays open.
 *
 * `transaction_commit` applies the queued operations in order as one atomic update, as the
 * acknowledgement of a `put` does for its key. It returns NO_SPACE, writing nothing, when the
 * operations do not fit the store; the transaction then stays open and the caller aborts it. An
 * empty transaction writes nothing.
 *
 * `transaction_abort` discards the queued operations and closes the transaction. It writes
 * nothing and changes no key or value.
 *
 * `snapshot_take` copies the content of the store into the one snapshot that the adapter holds,
 * replacing the snapshot that it held, without a flash operation. Later writes do not change the
 * snapshot. A snapshot is volatile state: `reopen` and every new mount discard it, and an adapter
 * that holds none answers `snapshot_get` as for an empty store.
 *
 * `snapshot_get` copies the value that the held snapshot has for a key, as `get` does for the
 * store. It returns INVALID_ARGUMENT for the arguments that `get` refuses, NOT_FOUND for a key that
 * the snapshot lacks, and BUFFER_TOO_SMALL; on every status other than OK, `value` and
 * `*value_length_out` are unchanged. */
struct kv_maintenance {
    enum kv_status (*collect)(void *context);
    enum kv_status (*transaction_begin)(void *context);
    enum kv_status (*transaction_put)(void *context, const uint8_t *key, size_t key_length_bytes,
                                      const uint8_t *value, size_t value_length_bytes);
    enum kv_status (*transaction_remove)(void *context, const uint8_t *key,
                                         size_t key_length_bytes);
    enum kv_status (*transaction_commit)(void *context);
    enum kv_status (*transaction_abort)(void *context);
    enum kv_status (*snapshot_take)(void *context);
    enum kv_status (*snapshot_get)(void *context, const uint8_t *key, size_t key_length_bytes,
                                   uint8_t *value, size_t value_capacity_bytes,
                                   size_t *value_length_out);
};

/* `maintenance` points to the library's maintenance operations, or is NULL for a library that has
 * none. The table is static and outlives the store. */
struct kv_store {
    void *context;
    enum kv_status (*put)(void *context, const uint8_t *key, size_t key_length_bytes,
                          const uint8_t *value, size_t value_length_bytes);
    enum kv_status (*get)(void *context, const uint8_t *key, size_t key_length_bytes,
                          uint8_t *value, size_t value_capacity_bytes, size_t *value_length_out);
    enum kv_status (*remove)(void *context, const uint8_t *key, size_t key_length_bytes);
    enum kv_status (*sync)(void *context);
    enum kv_status (*reopen)(void *context);
    const struct kv_maintenance *maintenance;
};

/* The contract of every adapter. The caller owns `context` and keeps it valid while the store is
 * used. Every callback returns INVALID_ARGUMENT for a NULL context, and IO_ERROR when the library
 * or the flash fails; each callback's other statuses are below.
 *
 * `put` atomically replaces one key. It returns INVALID_ARGUMENT, leaving the key unchanged, for a
 * NULL key or value, a value of zero length, or a key or value longer than the adapter's limit;
 * NO_SPACE when the store cannot hold the entry, which includes a key or value that the store's
 * record format cannot hold; and NO_MEMORY when an allocation fails.
 *
 * `get` copies the value of a key into `value` and its length into `*value_length_out`. A NULL
 * `value` is valid only with a zero capacity. It returns INVALID_ARGUMENT for a NULL key or
 * `value_length_out`, a NULL `value` with a nonzero capacity, or a key the adapter does not accept;
 * NOT_FOUND for an absent key; and BUFFER_TOO_SMALL when the capacity is below the value's length.
 * On every status other than OK, `value` and `*value_length_out` are unchanged.
 *
 * `remove` deletes one key. It returns INVALID_ARGUMENT for a NULL key or one the adapter does not
 * accept, and NOT_FOUND for an absent key. It returns NO_SPACE, changing nothing, when the store is
 * full and cannot record the deletion.
 *
 * `sync` establishes the store's durability boundary. `reopen` drops volatile state and recovers
 * the same backing image. */

#endif
