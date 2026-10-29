#include <string.h>

#include <oracle/oracle.h>

#include "executor.h"

void maintenance_note_violation(struct maintenance_executor *executor, const char *rule,
                                const char *details)
{
    executor->summary.violation.rule = rule;
    executor->summary.violation.operation = executor->current_operation;
    executor->summary.violation.details = details;
}

enum maintenance_status maintenance_check_state(struct maintenance_executor *executor,
                                                const struct ref_model *expected,
                                                const char *override_rule, const char *details)
{
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};

    if (!executor->checks) {
        return MAINTENANCE_STATUS_OK;
    }
    const enum oracle_status status =
        oracle_check_committed_state(&executor->store, expected, &result);

    if (status == ORACLE_STATUS_OK) {
        return MAINTENANCE_STATUS_OK;
    }
    if (status == ORACLE_STATUS_VIOLATION) {
        maintenance_note_violation(
            executor, override_rule != NULL ? override_rule : oracle_rule_name(result.rule),
            details);
        return MAINTENANCE_STATUS_OK;
    }
    return status == ORACLE_STATUS_NO_MEMORY ? MAINTENANCE_STATUS_NO_MEMORY
                                             : MAINTENANCE_STATUS_IO_ERROR;
}

enum maintenance_status maintenance_model_put(struct ref_model *model, uint32_t key_id,
                                              uint32_t generation)
{
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];

    if (wl_encode_key(key_id, key) != WL_STATUS_OK ||
        wl_encode_value(key_id, generation, value) != WL_STATUS_OK) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    return ref_model_put(model, key, sizeof(key), value, sizeof(value)) == REF_STATUS_OK
               ? MAINTENANCE_STATUS_OK
               : MAINTENANCE_STATUS_NO_MEMORY;
}

enum maintenance_status maintenance_model_delete(struct ref_model *model, uint32_t key_id)
{
    uint8_t key[WL_KEY_BYTES];

    if (wl_encode_key(key_id, key) != WL_STATUS_OK) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    return ref_model_delete(model, key, sizeof(key)) == REF_STATUS_OK
               ? MAINTENANCE_STATUS_OK
               : MAINTENANCE_STATUS_INVALID_ARGUMENT;
}

bool maintenance_model_has(const struct ref_model *model, uint32_t key_id)
{
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];
    size_t length = 0U;

    return wl_encode_key(key_id, key) == WL_STATUS_OK &&
           ref_model_get(model, key, sizeof(key), value, sizeof(value), &length) == REF_STATUS_OK;
}

bool maintenance_matches_model(const struct ref_model *model, uint32_t key_id, bool present,
                               const uint8_t *value, size_t value_length)
{
    uint8_t key[WL_KEY_BYTES];
    uint8_t expected[WL_VALUE_BYTES];
    size_t expected_length = 0U;

    if (wl_encode_key(key_id, key) != WL_STATUS_OK) {
        return false;
    }
    const enum ref_status status =
        ref_model_get(model, key, sizeof(key), expected, sizeof(expected), &expected_length);
    if (status == REF_STATUS_NOT_FOUND) {
        return !present;
    }
    return status == REF_STATUS_OK && present && expected_length == value_length &&
           memcmp(expected, value, value_length) == 0;
}

enum maintenance_status maintenance_compare_snapshot(struct maintenance_executor *executor,
                                                     const struct ref_model *expected)
{
    for (uint32_t key_id = 0U; executor->checks && key_id < executor->key_count; ++key_id) {
        uint8_t key[WL_KEY_BYTES];
        uint8_t actual[WL_VALUE_BYTES] = {0U};
        size_t length = 0U;

        if (wl_encode_key(key_id, key) != WL_STATUS_OK) {
            return MAINTENANCE_STATUS_INVALID_ARGUMENT;
        }
        const enum kv_status status = executor->store.maintenance->snapshot_get(
            executor->store.context, key, sizeof(key), actual, sizeof(actual), &length);
        if (status != KV_STATUS_OK && status != KV_STATUS_NOT_FOUND) {
            return MAINTENANCE_STATUS_IO_ERROR;
        }
        if (!maintenance_matches_model(expected, key_id, status == KV_STATUS_OK, actual, length)) {
            maintenance_note_violation(executor, MAINTENANCE_RULE_SNAPSHOT_MISMATCH,
                                       "a snapshot read differs from the model at the take");
            return MAINTENANCE_STATUS_OK;
        }
    }
    return MAINTENANCE_STATUS_OK;
}
