#ifndef WORKLOAD_WORKLOAD_H
#define WORKLOAD_WORKLOAD_H

#include <stdbool.h>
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

/* The operation kinds. GET, PUT and DELETE act on a key. RESTART restarts the library cold,
 * COLLECT runs its explicit garbage collection where it has one, and SNAPSHOT_CHECK takes a
 * snapshot and reads every workload key through it; these three carry no key. TRANSACTION_BEGIN,
 * the PUT and DELETE operations that follow it, and one TRANSACTION_COMMIT or TRANSACTION_ABORT
 * form a transaction. wl_generate draws only the first three kinds. */
enum wl_operation_kind {
    WL_OPERATION_GET = 0,
    WL_OPERATION_PUT = 1,
    WL_OPERATION_DELETE = 2,
    WL_OPERATION_RESTART = 3,
    WL_OPERATION_COLLECT = 4,
    WL_OPERATION_SNAPSHOT_CHECK = 5,
    WL_OPERATION_TRANSACTION_BEGIN = 6,
    WL_OPERATION_TRANSACTION_COMMIT = 7,
    WL_OPERATION_TRANSACTION_ABORT = 8
};

/* The number of operation kinds, and the most PUT and DELETE operations that one generated
 * transaction holds. */
#define WL_OPERATION_KIND_COUNT       9U
#define WL_TRANSACTION_MAX_OPERATIONS 3U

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

/* The weight of each operation kind in a mixed workload, indexed by `enum wl_operation_kind`.
 * The weights of the kinds GET to TRANSACTION_BEGIN are the relative frequencies of the operations
 * that start at the top level of the stream. The weights of TRANSACTION_COMMIT and
 * TRANSACTION_ABORT are the relative frequencies of the two ways that a transaction ends, and the
 * weights of PUT and DELETE are also the relative frequencies of the operations inside a
 * transaction. */
struct wl_mix {
    uint32_t weights[WL_OPERATION_KIND_COUNT];
};

/* Generates a mixed workload using the deterministic choice driver of `seed`. `operations` points
 * to `operation_count` writable entries; operation `i` has generation `i + 1`, whatever its kind.
 *
 * Each top-level operation draws its kind below the sum of the weights of the kinds GET to
 * TRANSACTION_BEGIN (the sum without TRANSACTION_BEGIN when fewer than 3 entries remain, so that a
 * transaction always fits), by the cumulative weights in kind order. GET, PUT and DELETE then draw
 * a key id below `key_count`; RESTART, COLLECT and SNAPSHOT_CHECK have key id 0. A transaction
 * draws its operation count n from 1 to the lesser of WL_TRANSACTION_MAX_OPERATIONS and the
 * entries that remain minus 2, then n operations, each a PUT with probability `weights[PUT]` over
 * the sum of the weights of PUT and DELETE, and otherwise a DELETE, with a key id below
 * `key_count`; it ends with a TRANSACTION_COMMIT with probability `weights[TRANSACTION_COMMIT]`
 * over the sum of the weights of the two ending kinds, and otherwise a TRANSACTION_ABORT. BEGIN,
 * COMMIT and ABORT carry key id 0. The stream always ends outside a transaction.
 *
 * With the weights of GET, PUT and DELETE each 1 and no other weight, the stream is that of
 * wl_generate; other equal weights give another stream, because a kind is drawn below the sum of
 * the weights. Failure leaves the caller's output array unchanged. Returns INVALID_ARGUMENT for
 * NULL pointers, zero keys or zero operations, a mix whose weights of the kinds GET to
 * SNAPSHOT_CHECK sum to 0, a mix with a TRANSACTION_BEGIN weight and no weight in PUT and DELETE or
 * in TRANSACTION_COMMIT and TRANSACTION_ABORT, a mix whose weights of the kinds GET to
 * TRANSACTION_BEGIN sum to more than UINT32_MAX, and a mix with a TRANSACTION_BEGIN weight whose
 * two ending weights sum to more than UINT32_MAX; COUNTER_OVERFLOW when `operation_count` does not
 * fit a 32-bit generation; NO_MEMORY; or CHOICE_ERROR. */
WL_WARN_UNUSED_RESULT enum wl_status wl_generate_mixed(uint64_t seed, uint32_t key_count,
                                                       const struct wl_mix *mix,
                                                       struct wl_operation *operations,
                                                       size_t operation_count);

/* Encodes a key identifier as exactly four little-endian bytes. Returns INVALID_ARGUMENT for NULL.
 */
WL_WARN_UNUSED_RESULT enum wl_status wl_encode_key(uint32_t key_id, uint8_t output[WL_KEY_BYTES]);

/* Encodes a self-describing 16-byte value: `WLV1`, key id, generation, and the complement of their
 * XOR, all numeric fields little-endian. Returns INVALID_ARGUMENT for NULL. */
WL_WARN_UNUSED_RESULT enum wl_status wl_encode_value(uint32_t key_id, uint32_t generation,
                                                     uint8_t output[WL_VALUE_BYTES]);

/* Decodes a value that wl_encode_value produced. Returns true, with the key id and the generation
 * in the outputs, when `value` holds exactly WL_VALUE_BYTES bytes that start with the magic and end
 * with the complement of the XOR of the key id and the generation. Returns false, leaving the
 * outputs unchanged, for a NULL pointer, another length, another magic or a check word that does
 * not match. */
WL_WARN_UNUSED_RESULT bool wl_decode_value(const uint8_t *value, size_t value_length,
                                           uint32_t *key_id_out, uint32_t *generation_out);

#endif
