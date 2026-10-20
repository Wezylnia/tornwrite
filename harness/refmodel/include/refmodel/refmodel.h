#ifndef REFMODEL_REFMODEL_H
#define REFMODEL_REFMODEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <kvapi/kvapi.h>

#if defined(__GNUC__) || defined(__clang__)
#define REF_WARN_UNUSED_RESULT __attribute__((warn_unused_result))
#else
#define REF_WARN_UNUSED_RESULT
#endif

enum ref_status {
    REF_STATUS_OK = 0,
    REF_STATUS_INVALID_ARGUMENT = -1,
    REF_STATUS_NO_MEMORY = -2,
    REF_STATUS_CAPACITY = -3,
    REF_STATUS_BUFFER_TOO_SMALL = -4,
    REF_STATUS_NOT_FOUND = -5,
    REF_STATUS_OUT_OF_RANGE = -6,
    REF_STATUS_COUNTER_OVERFLOW = -7
};

struct ref_model;

/* Creates an empty model with fixed unique-key, key-length, and value-length capacities. Keys and
 * values are copied. Clears `model_out` on failure. Returns INVALID_ARGUMENT, COUNTER_OVERFLOW, or
 * NO_MEMORY. */
REF_WARN_UNUSED_RESULT enum ref_status ref_model_create(size_t max_keys,
                                                        size_t max_key_length_bytes,
                                                        size_t max_value_length_bytes,
                                                        struct ref_model **model_out);

/* Creates an independent deep copy of `source`. Clears `clone_out` on failure. Returns
 * INVALID_ARGUMENT, COUNTER_OVERFLOW, or NO_MEMORY. */
REF_WARN_UNUSED_RESULT enum ref_status ref_model_clone(const struct ref_model *source,
                                                       struct ref_model **clone_out);

/* Releases the model and its allocations. Accepts NULL. */
void ref_model_destroy(struct ref_model *model);

/* Adds or replaces a key. A new unique key consumes one slot even after deletion. A zero-length
 * value is valid and may use a NULL pointer. Returns INVALID_ARGUMENT, CAPACITY, or NO_MEMORY. */
REF_WARN_UNUSED_RESULT enum ref_status ref_model_put(struct ref_model *model, const uint8_t *key,
                                                     size_t key_length_bytes, const uint8_t *value,
                                                     size_t value_length_bytes);

/* Returns a copied value. On BUFFER_TOO_SMALL or other errors, output bytes and length stay
 * unchanged. A zero-length stored value may use a NULL output. Returns INVALID_ARGUMENT,
 * BUFFER_TOO_SMALL, or NOT_FOUND. */
REF_WARN_UNUSED_RESULT enum ref_status ref_model_get(const struct ref_model *model,
                                                     const uint8_t *key, size_t key_length_bytes,
                                                     uint8_t *value, size_t value_capacity_bytes,
                                                     size_t *value_length_out);

/* Marks a key as part of the expected key universe without making it present. Returns
 * INVALID_ARGUMENT or CAPACITY. */
REF_WARN_UNUSED_RESULT enum ref_status
ref_model_track_key(struct ref_model *model, const uint8_t *key, size_t key_length_bytes);

/* Deletes a present value while retaining its key in the tracked universe. Returns INVALID_ARGUMENT
 * or NOT_FOUND. */
REF_WARN_UNUSED_RESULT enum ref_status ref_model_delete(struct ref_model *model, const uint8_t *key,
                                                        size_t key_length_bytes);

/* Copies the key at insertion index and reports whether it is present. present_out may be NULL
 * when the caller needs only the key. Returns INVALID_ARGUMENT, BUFFER_TOO_SMALL, or OUT_OF_RANGE.
 * Outputs stay unchanged on errors. */
REF_WARN_UNUSED_RESULT enum ref_status ref_model_key_at(const struct ref_model *model, size_t index,
                                                        uint8_t *key, size_t key_capacity_bytes,
                                                        size_t *key_length_out, bool *present_out);

/* Returns the number of unique keys tracked by the model. */
size_t ref_model_known_key_count(const struct ref_model *model);

/* Returns configured key capacity, or zero for NULL. */
size_t ref_model_max_key_length(const struct ref_model *model);

/* Returns configured value capacity, or zero for NULL. */
size_t ref_model_max_value_length(const struct ref_model *model);

/* Returns a KV interface backed by this model. The returned store does not own `model`. Its `put`
 * follows the kvapi contract and returns INVALID_ARGUMENT for an empty value. */
struct kv_store ref_model_as_store(struct ref_model *model);

#endif
