#include <stdlib.h>
#include <string.h>

#include <oracle/oracle.h>

#include "oracle_internal.h"

const char *oracle_rule_name(enum oracle_rule rule)
{
    switch (rule) {
    case ORACLE_RULE_CONFIRMED_WRITE_MISSING:
        return "confirmed_write_missing";
    case ORACLE_RULE_GHOST_VALUE:
        return "ghost_value";
    case ORACLE_RULE_CUT_PARTIAL_VALUE:
        return "cut_partial_value";
    case ORACLE_RULE_DELETED_KEY_RESURRECTED:
        return "deleted_key_resurrected";
    case ORACLE_RULE_RECOVERY_NOT_WRITABLE:
        return "recovery_not_writable";
    case ORACLE_RULE_MOUNT_DIVERGENCE:
        return "mount_divergence";
    case ORACLE_RULE_TRANSACTION_PARTIAL:
        return "transaction_partial";
    case ORACLE_RULE_NONE:
    default:
        return NULL;
    }
}

const char *oracle_failure_rule_name(enum oracle_status status)
{
    switch (status) {
    case ORACLE_STATUS_STORE_ERROR:
        return "store_error_during_check";
    case ORACLE_STATUS_INVALID_ARGUMENT:
    case ORACLE_STATUS_NO_MEMORY:
        return "oracle_check_not_run";
    case ORACLE_STATUS_OK:
    case ORACLE_STATUS_VIOLATION:
    default:
        return NULL;
    }
}

void oracle_set_result(struct oracle_result *result, enum oracle_rule rule,
                       enum kv_status store_status)
{
    result->rule = rule;
    result->store_status = store_status;
}

static bool oracle_store_has_read(const struct kv_store *store)
{
    return store != NULL && store->get != NULL;
}

static bool oracle_store_has_all(const struct kv_store *store)
{
    return oracle_store_has_read(store) && store->put != NULL && store->remove != NULL;
}

ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_judge_key(const struct ref_model *expected, const uint8_t *key, size_t key_length_bytes,
                 bool expected_present, uint8_t *expected_value, size_t value_capacity_bytes,
                 enum kv_status observed_status, const uint8_t *observed_value,
                 size_t observed_length, enum oracle_rule mismatch_rule,
                 struct oracle_result *result)
{
    if (!expected_present) {
        if (observed_status == KV_STATUS_NOT_FOUND) {
            return ORACLE_STATUS_OK;
        }
        if (observed_status == KV_STATUS_OK || observed_status == KV_STATUS_BUFFER_TOO_SMALL) {
            oracle_set_result(result, mismatch_rule, observed_status);
            return ORACLE_STATUS_VIOLATION;
        }
        oracle_set_result(result, ORACLE_RULE_NONE, observed_status);
        return ORACLE_STATUS_STORE_ERROR;
    }

    size_t expected_length = 0U;
    if (ref_model_get(expected, key, key_length_bytes, expected_value, value_capacity_bytes,
                      &expected_length) != REF_STATUS_OK) {
        oracle_set_result(result, ORACLE_RULE_NONE, KV_STATUS_IO_ERROR);
        return ORACLE_STATUS_INVALID_ARGUMENT;
    }
    /* The capacity is the model's largest value, so a stored value that does not fit differs from
     * the expected one. */
    if (observed_status == KV_STATUS_NOT_FOUND || observed_status == KV_STATUS_BUFFER_TOO_SMALL) {
        oracle_set_result(result, mismatch_rule, observed_status);
        return ORACLE_STATUS_VIOLATION;
    }
    if (observed_status != KV_STATUS_OK) {
        oracle_set_result(result, ORACLE_RULE_NONE, observed_status);
        return ORACLE_STATUS_STORE_ERROR;
    }
    if (expected_length != observed_length ||
        memcmp(expected_value, observed_value, expected_length) != 0) {
        oracle_set_result(result, mismatch_rule, observed_status);
        return ORACLE_STATUS_VIOLATION;
    }
    return ORACLE_STATUS_OK;
}

static ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_compare_one(const struct kv_store *store, const struct ref_model *expected,
                   const uint8_t *key, size_t key_length_bytes, bool expected_present,
                   uint8_t *expected_value, uint8_t *observed_value, size_t value_capacity_bytes,
                   enum oracle_rule mismatch_rule, struct oracle_result *result)
{
    size_t observed_length = 0U;
    const enum kv_status observed_status =
        store->get(store->context, key, key_length_bytes, observed_value, value_capacity_bytes,
                   &observed_length);
    return oracle_judge_key(expected, key, key_length_bytes, expected_present, expected_value,
                            value_capacity_bytes, observed_status, observed_value, observed_length,
                            mismatch_rule, result);
}

static ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_compare_model(const struct kv_store *store, const struct ref_model *expected,
                     enum oracle_rule mismatch_rule, struct oracle_result *result)
{
    const size_t key_capacity = ref_model_max_key_length(expected);
    const size_t value_capacity = ref_model_max_value_length(expected);
    uint8_t *key = malloc(key_capacity);
    uint8_t *expected_value = malloc(value_capacity);
    uint8_t *observed_value = malloc(value_capacity);
    if (key == NULL || expected_value == NULL || observed_value == NULL) {
        free(observed_value);
        free(expected_value);
        free(key);
        return ORACLE_STATUS_NO_MEMORY;
    }

    enum oracle_status status = ORACLE_STATUS_OK;
    const size_t known_count = ref_model_known_key_count(expected);
    for (size_t index = 0U; index < known_count && status == ORACLE_STATUS_OK; ++index) {
        size_t key_length = 0U;
        bool present = false;
        const enum ref_status ref_status =
            ref_model_key_at(expected, index, key, key_capacity, &key_length, &present);
        if (ref_status != REF_STATUS_OK) {
            status = ORACLE_STATUS_INVALID_ARGUMENT;
        } else {
            const enum oracle_rule key_rule =
                mismatch_rule == ORACLE_RULE_CONFIRMED_WRITE_MISSING && !present
                    ? ORACLE_RULE_GHOST_VALUE
                    : mismatch_rule;
            status = oracle_compare_one(store, expected, key, key_length, present, expected_value,
                                        observed_value, value_capacity, key_rule, result);
        }
    }
    free(observed_value);
    free(expected_value);
    free(key);
    return status;
}

ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_check_committed_state(const struct kv_store *store, const struct ref_model *expected,
                             struct oracle_result *result_out)
{
    if (!oracle_store_has_read(store) || expected == NULL || result_out == NULL) {
        return ORACLE_STATUS_INVALID_ARGUMENT;
    }
    oracle_set_result(result_out, ORACLE_RULE_NONE, KV_STATUS_OK);
    return oracle_compare_model(store, expected, ORACLE_RULE_CONFIRMED_WRITE_MISSING, result_out);
}

static bool oracle_is_target_key(const uint8_t *candidate, size_t candidate_length,
                                 const uint8_t *target, size_t target_length)
{
    return candidate_length == target_length && memcmp(candidate, target, candidate_length) == 0;
}

static bool oracle_model_values_equal(const struct ref_model *first, const struct ref_model *second,
                                      const uint8_t *key, size_t key_length, uint8_t *first_value,
                                      uint8_t *second_value, size_t value_capacity)
{
    size_t first_length = 0U;
    size_t second_length = 0U;
    const enum ref_status first_status =
        ref_model_get(first, key, key_length, first_value, value_capacity, &first_length);
    const enum ref_status second_status =
        ref_model_get(second, key, key_length, second_value, value_capacity, &second_length);
    if (first_status == REF_STATUS_NOT_FOUND || second_status == REF_STATUS_NOT_FOUND) {
        return first_status == second_status;
    }
    return first_status == REF_STATUS_OK && second_status == REF_STATUS_OK &&
           first_length == second_length && memcmp(first_value, second_value, first_length) == 0;
}

static ORACLE_WARN_UNUSED_RESULT enum oracle_status oracle_model_key_list_equal(
    const struct ref_model *first, const struct ref_model *second, const struct ref_model *source,
    const uint8_t *target, size_t target_length, size_t key_capacity, size_t value_capacity,
    uint8_t *key, uint8_t *first_value, uint8_t *second_value, bool *equal_out)
{
    for (size_t index = 0U; index < ref_model_known_key_count(source) && *equal_out; ++index) {
        size_t key_length = 0U;
        if (ref_model_key_at(source, index, key, key_capacity, &key_length, NULL) !=
            REF_STATUS_OK) {
            return ORACLE_STATUS_INVALID_ARGUMENT;
        }
        if (!oracle_is_target_key(key, key_length, target, target_length)) {
            *equal_out = oracle_model_values_equal(first, second, key, key_length, first_value,
                                                   second_value, value_capacity);
        }
    }
    return ORACLE_STATUS_OK;
}

static ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_models_equal_except_key(const struct ref_model *first, const struct ref_model *second,
                               const uint8_t *target, size_t target_length, bool *equal_out)
{
    const size_t key_capacity = ref_model_max_key_length(first) > ref_model_max_key_length(second)
                                    ? ref_model_max_key_length(first)
                                    : ref_model_max_key_length(second);
    const size_t value_capacity =
        ref_model_max_value_length(first) > ref_model_max_value_length(second)
            ? ref_model_max_value_length(first)
            : ref_model_max_value_length(second);
    uint8_t *key = malloc(key_capacity);
    uint8_t *first_value = malloc(value_capacity);
    uint8_t *second_value = malloc(value_capacity);
    if (key == NULL || first_value == NULL || second_value == NULL) {
        free(second_value);
        free(first_value);
        free(key);
        return ORACLE_STATUS_NO_MEMORY;
    }

    *equal_out = true;
    enum oracle_status status =
        oracle_model_key_list_equal(first, second, first, target, target_length, key_capacity,
                                    value_capacity, key, first_value, second_value, equal_out);
    if (status == ORACLE_STATUS_OK && *equal_out) {
        status =
            oracle_model_key_list_equal(first, second, second, target, target_length, key_capacity,
                                        value_capacity, key, first_value, second_value, equal_out);
    }
    free(second_value);
    free(first_value);
    free(key);
    return status;
}

ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_check_cut_atomicity(const struct kv_store *store, const struct ref_model *before,
                           const struct ref_model *after, const uint8_t *key,
                           size_t key_length_bytes, struct oracle_result *result_out)
{
    if (!oracle_store_has_read(store) || before == NULL || after == NULL || key == NULL ||
        key_length_bytes == 0U || result_out == NULL) {
        return ORACLE_STATUS_INVALID_ARGUMENT;
    }
    oracle_set_result(result_out, ORACLE_RULE_NONE, KV_STATUS_OK);
    bool models_equal = false;
    enum oracle_status status =
        oracle_models_equal_except_key(before, after, key, key_length_bytes, &models_equal);
    if (status != ORACLE_STATUS_OK || !models_equal) {
        return status == ORACLE_STATUS_OK ? ORACLE_STATUS_INVALID_ARGUMENT : status;
    }
    return oracle_check_either_state(store, before, after, ORACLE_RULE_CUT_PARTIAL_VALUE,
                                     result_out);
}

ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_check_group_atomicity(const struct kv_store *store, const struct ref_model *before,
                             const struct ref_model *after, struct oracle_result *result_out)
{
    if (!oracle_store_has_read(store) || before == NULL || after == NULL || result_out == NULL) {
        return ORACLE_STATUS_INVALID_ARGUMENT;
    }
    oracle_set_result(result_out, ORACLE_RULE_NONE, KV_STATUS_OK);
    return oracle_check_either_state(store, before, after, ORACLE_RULE_TRANSACTION_PARTIAL,
                                     result_out);
}

static ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_check_absent(const struct kv_store *store, const uint8_t *key, size_t key_length_bytes,
                    enum oracle_rule rule, struct oracle_result *result_out)
{
    if (!oracle_store_has_read(store) || key == NULL || key_length_bytes == 0U ||
        result_out == NULL) {
        return ORACLE_STATUS_INVALID_ARGUMENT;
    }
    size_t ignored_length = 0U;
    const enum kv_status status =
        store->get(store->context, key, key_length_bytes, NULL, 0U, &ignored_length);
    oracle_set_result(result_out, ORACLE_RULE_NONE, status);
    if (status == KV_STATUS_NOT_FOUND) {
        return ORACLE_STATUS_OK;
    }
    if (status == KV_STATUS_OK || status == KV_STATUS_BUFFER_TOO_SMALL) {
        oracle_set_result(result_out, rule, status);
        return ORACLE_STATUS_VIOLATION;
    }
    return ORACLE_STATUS_STORE_ERROR;
}

ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_check_never_written_absent(const struct kv_store *store, const uint8_t *key,
                                  size_t key_length_bytes, struct oracle_result *result_out)
{
    return oracle_check_absent(store, key, key_length_bytes, ORACLE_RULE_GHOST_VALUE, result_out);
}

ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_check_deleted_absent(const struct kv_store *store, const uint8_t *key,
                            size_t key_length_bytes, struct oracle_result *result_out)
{
    return oracle_check_absent(store, key, key_length_bytes, ORACLE_RULE_DELETED_KEY_RESURRECTED,
                               result_out);
}

ORACLE_WARN_UNUSED_RESULT enum oracle_status oracle_check_writable_after_recovery(
    const struct kv_store *store, const uint8_t *probe_key, size_t probe_key_length_bytes,
    const uint8_t *probe_value, size_t probe_value_length_bytes, struct oracle_result *result_out)
{
    if (!oracle_store_has_all(store) || probe_key == NULL || probe_key_length_bytes == 0U ||
        probe_value == NULL || probe_value_length_bytes == 0U || result_out == NULL) {
        return ORACLE_STATUS_INVALID_ARGUMENT;
    }
    const enum oracle_status absent_status =
        oracle_check_never_written_absent(store, probe_key, probe_key_length_bytes, result_out);
    if (absent_status != ORACLE_STATUS_OK) {
        return absent_status;
    }
    oracle_set_result(result_out, ORACLE_RULE_NONE, KV_STATUS_OK);
    uint8_t *observed = malloc(probe_value_length_bytes);
    if (observed == NULL) {
        return ORACLE_STATUS_NO_MEMORY;
    }
    enum kv_status store_status = store->put(store->context, probe_key, probe_key_length_bytes,
                                             probe_value, probe_value_length_bytes);
    if (store_status != KV_STATUS_OK) {
        free(observed);
        oracle_set_result(result_out, ORACLE_RULE_RECOVERY_NOT_WRITABLE, store_status);
        return ORACLE_STATUS_VIOLATION;
    }
    size_t observed_length = 0U;
    store_status = store->get(store->context, probe_key, probe_key_length_bytes, observed,
                              probe_value_length_bytes, &observed_length);
    const bool value_matches = store_status == KV_STATUS_OK &&
                               observed_length == probe_value_length_bytes &&
                               memcmp(observed, probe_value, observed_length) == 0;
    const enum kv_status remove_status =
        store->remove(store->context, probe_key, probe_key_length_bytes);
    free(observed);
    if (!value_matches || remove_status != KV_STATUS_OK) {
        oracle_set_result(result_out, ORACLE_RULE_RECOVERY_NOT_WRITABLE,
                          value_matches ? remove_status : store_status);
        return ORACLE_STATUS_VIOLATION;
    }
    oracle_set_result(result_out, ORACLE_RULE_NONE, KV_STATUS_OK);
    return ORACLE_STATUS_OK;
}

/* Reports whether a get finished its lookup: the key was found, was absent, or holds a value that
 * does not fit the buffer. */
static bool oracle_is_lookup_result(enum kv_status status)
{
    return status == KV_STATUS_OK || status == KV_STATUS_NOT_FOUND ||
           status == KV_STATUS_BUFFER_TOO_SMALL;
}

static ORACLE_WARN_UNUSED_RESULT enum oracle_status
oracle_compare_mount_key(const struct kv_store *first_mount, const struct kv_store *second_mount,
                         const uint8_t *key, size_t key_length, uint8_t *first_value,
                         uint8_t *second_value, size_t value_capacity,
                         struct oracle_result *result_out)
{
    size_t first_length = 0U;
    size_t second_length = 0U;
    const enum kv_status first_status = first_mount->get(
        first_mount->context, key, key_length, first_value, value_capacity, &first_length);
    const enum kv_status second_status = second_mount->get(
        second_mount->context, key, key_length, second_value, value_capacity, &second_length);
    const bool first_valid = oracle_is_lookup_result(first_status);
    const bool second_valid = oracle_is_lookup_result(second_status);
    if (!first_valid || !second_valid) {
        oracle_set_result(result_out, ORACLE_RULE_NONE, first_valid ? second_status : first_status);
        return ORACLE_STATUS_STORE_ERROR;
    }
    /* Two values that do not fit are not read, so they cannot be compared. */
    if (first_status == KV_STATUS_BUFFER_TOO_SMALL && second_status == KV_STATUS_BUFFER_TOO_SMALL) {
        oracle_set_result(result_out, ORACLE_RULE_NONE, KV_STATUS_BUFFER_TOO_SMALL);
        return ORACLE_STATUS_STORE_ERROR;
    }
    if (first_status != second_status || first_length != second_length ||
        (first_status == KV_STATUS_OK && memcmp(first_value, second_value, first_length) != 0)) {
        oracle_set_result(result_out, ORACLE_RULE_MOUNT_DIVERGENCE, first_status);
        return ORACLE_STATUS_VIOLATION;
    }
    return ORACLE_STATUS_OK;
}

ORACLE_WARN_UNUSED_RESULT enum oracle_status oracle_check_mount_determinism(
    const struct kv_store *first_mount, const struct kv_store *second_mount,
    const struct ref_model *key_universe, struct oracle_result *result_out)
{
    if (!oracle_store_has_read(first_mount) || !oracle_store_has_read(second_mount) ||
        key_universe == NULL || result_out == NULL) {
        return ORACLE_STATUS_INVALID_ARGUMENT;
    }
    const size_t key_capacity = ref_model_max_key_length(key_universe);
    const size_t value_capacity = ref_model_max_value_length(key_universe);
    uint8_t *key = malloc(key_capacity);
    uint8_t *first_value = malloc(value_capacity);
    uint8_t *second_value = malloc(value_capacity);
    if (key == NULL || first_value == NULL || second_value == NULL) {
        free(second_value);
        free(first_value);
        free(key);
        return ORACLE_STATUS_NO_MEMORY;
    }

    oracle_set_result(result_out, ORACLE_RULE_NONE, KV_STATUS_OK);
    enum oracle_status result = ORACLE_STATUS_OK;
    for (size_t index = 0U;
         index < ref_model_known_key_count(key_universe) && result == ORACLE_STATUS_OK; ++index) {
        size_t key_length = 0U;
        if (ref_model_key_at(key_universe, index, key, key_capacity, &key_length, NULL) !=
            REF_STATUS_OK) {
            result = ORACLE_STATUS_INVALID_ARGUMENT;
        } else {
            result =
                oracle_compare_mount_key(first_mount, second_mount, key, key_length, first_value,
                                         second_value, value_capacity, result_out);
        }
    }
    free(second_value);
    free(first_value);
    free(key);
    return result;
}
