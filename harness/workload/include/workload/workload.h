#ifndef WORKLOAD_WORKLOAD_H
#define WORKLOAD_WORKLOAD_H

#include <stddef.h>
#include <stdint.h>

#define WL_KEY_BYTES   4U
#define WL_VALUE_BYTES 16U

#if defined(__GNUC__) || defined(__clang__)
#define WL_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define WL_WARN_UNUSED_RESULT
#endif

enum wl_status {
    WL_STATUS_OK = 0,
    WL_STATUS_INVALID_ARGUMENT = -1,
    WL_STATUS_COUNTER_OVERFLOW = -2,
    WL_STATUS_NO_MEMORY = -3,
    WL_STATUS_CHOICE_ERROR = -4
};

enum wl_operation_kind { WL_OPERATION_GET = 0, WL_OPERATION_PUT = 1, WL_OPERATION_DELETE = 2 };

struct wl_operation {
    enum wl_operation_kind kind;
    uint32_t key_id;
    uint32_t generation;
};

/* Generates GET, PUT, and DELETE operations using the deterministic choice driver. `operations`
 * points to `operation_count` writable entries. PUT generations are one-based sequence numbers.
 * Failure leaves the caller's output array unchanged. Returns INVALID_ARGUMENT, COUNTER_OVERFLOW,
 * NO_MEMORY, or CHOICE_ERROR. */
WL_WARN_UNUSED_RESULT enum wl_status wl_generate(uint64_t seed, uint32_t key_count,
                                                 struct wl_operation *operations,
                                                 size_t operation_count);

/* Encodes a key identifier as exactly four little-endian bytes. Returns INVALID_ARGUMENT for NULL.
 */
WL_WARN_UNUSED_RESULT enum wl_status wl_encode_key(uint32_t key_id, uint8_t output[WL_KEY_BYTES]);

/* Encodes a self-describing 16-byte value: `WLV1`, key id, generation, and the complement of their
 * XOR, all numeric fields little-endian. Returns INVALID_ARGUMENT for NULL. */
WL_WARN_UNUSED_RESULT enum wl_status wl_encode_value(uint32_t key_id, uint32_t generation,
                                                     uint8_t output[WL_VALUE_BYTES]);

#endif
