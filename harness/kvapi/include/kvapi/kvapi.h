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

/* `put` atomically replaces one key. A value of zero length is INVALID_ARGUMENT and leaves the key
 * unchanged. `get` returns NOT_FOUND for an absent key and leaves outputs
 * unchanged on errors. `remove` returns NOT_FOUND for an absent key. `sync` establishes the store's
 * durability boundary. `reopen` drops volatile state and recovers the same backing image. The
 * caller owns `context` and keeps it valid while the store is used. */

#endif
