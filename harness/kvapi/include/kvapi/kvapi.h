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

struct kv_store {
    void *context;
    enum kv_status (*put)(void *context, const uint8_t *key, size_t key_length_bytes,
                          const uint8_t *value, size_t value_length_bytes);
    enum kv_status (*get)(void *context, const uint8_t *key, size_t key_length_bytes,
                          uint8_t *value, size_t value_capacity_bytes, size_t *value_length_out);
    enum kv_status (*remove)(void *context, const uint8_t *key, size_t key_length_bytes);
    enum kv_status (*sync)(void *context);
    enum kv_status (*reopen)(void *context);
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
 * accept, and NOT_FOUND for an absent key.
 *
 * `sync` establishes the store's durability boundary. `reopen` drops volatile state and recovers
 * the same backing image. */

#endif
