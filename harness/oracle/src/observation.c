#include <stdlib.h>
#include <string.h>

#include "oracle_internal.h"

/* One read of every tracked key. Entry i holds the key, the status of its get, and the value that
 * the get returned. The scratch buffers serve the judgement of a model. */
struct oracle_observation {
    size_t count;
    size_t key_capacity_bytes;
    size_t value_capacity_bytes;
    uint8_t *keys;
    size_t *key_lengths;
    enum kv_status *statuses;
    size_t *value_lengths;
    uint8_t *values;
    uint8_t *scratch_key;
    uint8_t *scratch_value;
};

static size_t oracle_larger(size_t first, size_t second)
{
    return first > second ? first : second;
}

static void oracle_observation_destroy(struct oracle_observation *observation)
{
    free(observation->scratch_value);
    free(observation->scratch_key);
    free(observation->values);
    free(observation->value_lengths);
    free(observation->statuses);
    free(observation->key_lengths);
    free(observation->keys);
}

/* Allocates room for the keys of both models. The buffers are zeroed, and every pointer is freed
 * by oracle_observation_destroy even after a failure. */
static ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_observation_create(struct oracle_observation *observation, const struct ref_model *before,
                          const struct ref_model *after)
{
    const size_t capacity =
        ref_model_known_key_count(before) + ref_model_known_key_count(after) + 1U;
    memset(observation, 0, sizeof(*observation));
    observation->key_capacity_bytes =
        oracle_larger(ref_model_max_key_length(before), ref_model_max_key_length(after));
    observation->value_capacity_bytes =
        oracle_larger(ref_model_max_value_length(before), ref_model_max_value_length(after));
    observation->keys = calloc(capacity, observation->key_capacity_bytes);
    observation->key_lengths = calloc(capacity, sizeof(*observation->key_lengths));
    observation->statuses = calloc(capacity, sizeof(*observation->statuses));
    observation->value_lengths = calloc(capacity, sizeof(*observation->value_lengths));
    observation->values = calloc(capacity, observation->value_capacity_bytes);
    observation->scratch_key = calloc(1U, observation->key_capacity_bytes);
    observation->scratch_value = calloc(1U, observation->value_capacity_bytes);
    if (observation->keys == NULL || observation->key_lengths == NULL ||
        observation->statuses == NULL || observation->value_lengths == NULL ||
        observation->values == NULL || observation->scratch_key == NULL ||
        observation->scratch_value == NULL) {
        oracle_observation_destroy(observation);
        return ORACLE_STATUS_NO_MEMORY;
    }
    return ORACLE_STATUS_OK;
}

/* Returns the entry of `key`, or the entry count when the key was not read. */
static size_t oracle_observation_find(const struct oracle_observation *observation,
                                      const uint8_t *key, size_t key_length_bytes)
{
    for (size_t entry = 0U; entry < observation->count; ++entry) {
        if (observation->key_lengths[entry] == key_length_bytes &&
            memcmp(&observation->keys[entry * observation->key_capacity_bytes], key,
                   key_length_bytes) == 0) {
            return entry;
        }
    }
    return observation->count;
}

static void oracle_observation_read(struct oracle_observation *observation,
                                    const struct kv_store *store, const uint8_t *key,
                                    size_t key_length_bytes)
{
    const size_t entry = observation->count++;
    uint8_t *value = &observation->values[entry * observation->value_capacity_bytes];
    size_t value_length = 0U;
    memcpy(&observation->keys[entry * observation->key_capacity_bytes], key, key_length_bytes);
    observation->key_lengths[entry] = key_length_bytes;
    observation->statuses[entry] = store->get(store->context, key, key_length_bytes, value,
                                              observation->value_capacity_bytes, &value_length);
    observation->value_lengths[entry] =
        observation->statuses[entry] == KV_STATUS_OK ? value_length : 0U;
}

/* Reads the keys of `model` that the observation does not hold yet. */
static ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_observation_read_new_keys(struct oracle_observation *observation,
                                 const struct kv_store *store, const struct ref_model *model)
{
    for (size_t index = 0U; index < ref_model_known_key_count(model); ++index) {
        size_t key_length = 0U;
        if (ref_model_key_at(model, index, observation->scratch_key,
                             observation->key_capacity_bytes, &key_length, NULL) != REF_STATUS_OK) {
            return ORACLE_STATUS_INVALID_ARGUMENT;
        }
        if (oracle_observation_find(observation, observation->scratch_key, key_length) ==
            observation->count) {
            oracle_observation_read(observation, store, observation->scratch_key, key_length);
        }
    }
    return ORACLE_STATUS_OK;
}

/* Judges the observation against `expected`, key by key in the model's order, and stops at the
 * first key that is not OK. */
static ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_observation_judge(struct oracle_observation *observation, const struct ref_model *expected,
                         enum oracle_rule mismatch_rule, struct oracle_result *result)
{
    enum oracle_status status = ORACLE_STATUS_OK;
    for (size_t index = 0U;
         index < ref_model_known_key_count(expected) && status == ORACLE_STATUS_OK; ++index) {
        size_t key_length = 0U;
        bool present = false;
        if (ref_model_key_at(expected, index, observation->scratch_key,
                             observation->key_capacity_bytes, &key_length,
                             &present) != REF_STATUS_OK) {
            return ORACLE_STATUS_INVALID_ARGUMENT;
        }
        const size_t entry =
            oracle_observation_find(observation, observation->scratch_key, key_length);
        if (entry == observation->count) {
            return ORACLE_STATUS_INVALID_ARGUMENT;
        }
        status = oracle_judge_key(expected, observation->scratch_key, key_length, present,
                                  observation->scratch_value, observation->value_capacity_bytes,
                                  observation->statuses[entry],
                                  &observation->values[entry * observation->value_capacity_bytes],
                                  observation->value_lengths[entry], mismatch_rule, result);
    }
    return status;
}

ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_check_either_state(const struct kv_store *store, const struct ref_model *before,
                          const struct ref_model *after, enum oracle_rule mismatch_rule,
                          struct oracle_result *result_out)
{
    struct oracle_observation observation;
    enum oracle_status status = oracle_observation_create(&observation, before, after);
    if (status != ORACLE_STATUS_OK) {
        return status;
    }
    status = oracle_observation_read_new_keys(&observation, store, before);
    if (status == ORACLE_STATUS_OK) {
        status = oracle_observation_read_new_keys(&observation, store, after);
    }
    if (status == ORACLE_STATUS_OK) {
        status = oracle_observation_judge(&observation, before, mismatch_rule, result_out);
    }
    if (status == ORACLE_STATUS_VIOLATION) {
        status = oracle_observation_judge(&observation, after, mismatch_rule, result_out);
        if (status == ORACLE_STATUS_OK) {
            oracle_set_result(result_out, ORACLE_RULE_NONE, KV_STATUS_OK);
        }
    }
    oracle_observation_destroy(&observation);
    return status;
}
