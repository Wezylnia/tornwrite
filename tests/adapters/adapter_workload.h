#ifndef FLASH_DURABILITY_TESTS_ADAPTERS_ADAPTER_WORKLOAD_H
#define FLASH_DURABILITY_TESTS_ADAPTERS_ADAPTER_WORKLOAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <kvapi/kvapi.h>
#include <oracle/oracle.h>
#include <refmodel/refmodel.h>
#include <workload/workload.h>

/* Runs a seeded workload against an adapter's store and the reference model together. After every
 * operation the store's result must match the model's, and the committed-state oracle must hold
 * for every tracked key. */

struct adapter_workload {
    const struct kv_store *store;
    struct ref_model *model;
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];
    uint8_t observed[WL_VALUE_BYTES];
    uint8_t expected[WL_VALUE_BYTES];
};

static inline bool adapter_workload_put(struct adapter_workload *workload,
                                        const struct wl_operation *operation)
{
    if (wl_encode_value(operation->key_id, operation->generation, workload->value) !=
        WL_STATUS_OK) {
        return false;
    }
    return workload->store->put(workload->store->context, workload->key, sizeof(workload->key),
                                workload->value, sizeof(workload->value)) == KV_STATUS_OK &&
           ref_model_put(workload->model, workload->key, sizeof(workload->key), workload->value,
                         sizeof(workload->value)) == REF_STATUS_OK;
}

static inline bool adapter_workload_delete(struct adapter_workload *workload)
{
    const enum kv_status actual =
        workload->store->remove(workload->store->context, workload->key, sizeof(workload->key));
    const enum ref_status expected =
        ref_model_delete(workload->model, workload->key, sizeof(workload->key));
    return (expected == REF_STATUS_OK && actual == KV_STATUS_OK) ||
           (expected == REF_STATUS_NOT_FOUND && actual == KV_STATUS_NOT_FOUND);
}

static inline bool adapter_workload_get(struct adapter_workload *workload)
{
    size_t expected_length = 0U;
    size_t observed_length = 0U;
    const enum ref_status expected =
        ref_model_get(workload->model, workload->key, sizeof(workload->key), workload->expected,
                      sizeof(workload->expected), &expected_length);
    const enum kv_status actual =
        workload->store->get(workload->store->context, workload->key, sizeof(workload->key),
                             workload->observed, sizeof(workload->observed), &observed_length);
    if (expected == REF_STATUS_NOT_FOUND) {
        return actual == KV_STATUS_NOT_FOUND;
    }
    return expected == REF_STATUS_OK && actual == KV_STATUS_OK &&
           expected_length == observed_length &&
           memcmp(workload->expected, workload->observed, expected_length) == 0;
}

static inline bool adapter_workload_step(struct adapter_workload *workload,
                                         const struct wl_operation *operation)
{
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    bool applied = false;
    if (wl_encode_key(operation->key_id, workload->key) != WL_STATUS_OK ||
        ref_model_track_key(workload->model, workload->key, sizeof(workload->key)) !=
            REF_STATUS_OK) {
        return false;
    }
    if (operation->kind == WL_OPERATION_PUT) {
        applied = adapter_workload_put(workload, operation);
    } else if (operation->kind == WL_OPERATION_DELETE) {
        applied = adapter_workload_delete(workload);
    } else if (operation->kind == WL_OPERATION_GET) {
        applied = adapter_workload_get(workload);
    }
    return applied && oracle_check_committed_state(workload->store, workload->model, &result) ==
                          ORACLE_STATUS_OK;
}

/* Applies every operation in order and stops at the first mismatch. */
static inline bool adapter_workload_run(struct adapter_workload *workload,
                                        const struct wl_operation *operations,
                                        size_t operation_count)
{
    for (size_t index = 0U; index < operation_count; ++index) {
        if (!adapter_workload_step(workload, &operations[index])) {
            return false;
        }
    }
    return true;
}

#endif
