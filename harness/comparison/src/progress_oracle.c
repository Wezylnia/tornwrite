/* The oracle check of the final recovery of a progress measure. */

#include "progress_oracle.h"

#include <stddef.h>
#include <stdint.h>

#include <comparison/comparison.h>
#include <kvapi/kvapi.h>
#include <oracle/oracle.h>
#include <refmodel/refmodel.h>
#include <workload/workload.h>

/* Applies an accepted operation to `model`: a delete, or a put of the operation's generation. The
 * model is sized for the workload, so a put it refuses is a device error. */
static enum comparison_status comparison_apply_to_model(struct ref_model *model,
                                                        const struct wl_operation *operation)
{
    struct kv_store store = ref_model_as_store(model);
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];

    if (wl_encode_key(operation->key_id, key) != WL_STATUS_OK) {
        return COMPARISON_STATUS_DEVICE_ERROR;
    }
    if (operation->kind == WL_OPERATION_DELETE) {
        (void)store.remove(store.context, key, sizeof(key)); /* either way the key ends absent */
        return COMPARISON_STATUS_OK;
    }
    if (wl_encode_value(operation->key_id, operation->generation, value) != WL_STATUS_OK) {
        return COMPARISON_STATUS_DEVICE_ERROR;
    }
    if (store.put(store.context, key, sizeof(key), value, sizeof(value)) != KV_STATUS_OK) {
        return COMPARISON_STATUS_DEVICE_ERROR;
    }
    return COMPARISON_STATUS_OK;
}

/* Creates an empty model for the workload's keys and tracks every one of them. */
static enum comparison_status
comparison_create_tracked_model(const struct comparison_config *config,
                                struct ref_model **model_out)
{
    enum ref_status status =
        ref_model_create(config->key_count, WL_KEY_BYTES, WL_VALUE_BYTES, model_out);

    if (status == REF_STATUS_NO_MEMORY) {
        return COMPARISON_STATUS_NO_MEMORY;
    }
    if (status != REF_STATUS_OK) {
        return COMPARISON_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t key_id = 0U; key_id < config->key_count; ++key_id) {
        uint8_t key[WL_KEY_BYTES];

        if (wl_encode_key(key_id, key) != WL_STATUS_OK ||
            ref_model_track_key(*model_out, key, sizeof(key)) != REF_STATUS_OK) {
            return COMPARISON_STATUS_DEVICE_ERROR;
        }
    }
    return COMPARISON_STATUS_OK;
}

/* Applies the run's accepted updates before the cut step to `before`, and those up to and
 * including the cut step to `after`. */
static enum comparison_status comparison_build_models(const struct comparison_config *config,
                                                      const struct comparison_run *run,
                                                      const struct wl_operation *operations,
                                                      size_t cut_step, struct ref_model *before,
                                                      struct ref_model *after)
{
    for (size_t index = 0U; index <= cut_step; ++index) {
        const struct comparison_step *step = &run->steps[index];
        const struct wl_operation *operation = NULL;
        enum comparison_status status = COMPARISON_STATUS_OK;

        if (step->kind == COMPARISON_STEP_RESTART || step->kind == COMPARISON_STEP_GET) {
            continue;
        }
        if (step->operation_index >= config->operation_count) {
            return COMPARISON_STATUS_INVALID_ARGUMENT;
        }
        operation = &operations[step->operation_index];
        if (operation->kind == WL_OPERATION_PUT && step->status != KV_STATUS_OK) {
            continue;
        }
        if (index < cut_step) {
            status = comparison_apply_to_model(before, operation);
        }
        if (status == COMPARISON_STATUS_OK) {
            status = comparison_apply_to_model(after, operation);
        }
        if (status != COMPARISON_STATUS_OK) {
            return status;
        }
    }
    return COMPARISON_STATUS_OK;
}

/* Runs the atomicity check of the cut key on the session's store and copies its outcome. A store
 * read that fails is an outcome: the call returns OK and sets `execution_failed`. */
static enum comparison_status comparison_run_oracle(const struct comparison_session *session,
                                                    const struct ref_model *before,
                                                    const struct ref_model *after,
                                                    const uint8_t *cut_key, size_t cut_key_length,
                                                    struct comparison_progress_oracle *oracle_out)
{
    const struct kv_store store = session->target->as_store(session->adapter);
    struct oracle_result result = {ORACLE_RULE_NONE, KV_STATUS_OK};
    const enum oracle_status status =
        oracle_check_cut_atomicity(&store, before, after, cut_key, cut_key_length, &result);

    if (status == ORACLE_STATUS_NO_MEMORY) {
        return COMPARISON_STATUS_NO_MEMORY;
    }
    if (status != ORACLE_STATUS_OK && status != ORACLE_STATUS_VIOLATION &&
        status != ORACLE_STATUS_STORE_ERROR) {
        return COMPARISON_STATUS_INVALID_ARGUMENT;
    }
    oracle_out->rule = result.rule;
    oracle_out->execution_failed = status == ORACLE_STATUS_STORE_ERROR;
    oracle_out->store_status = result.store_status;
    return COMPARISON_STATUS_OK;
}

enum comparison_status comparison_check_final_state(const struct comparison_session *session,
                                                    const struct comparison_config *config,
                                                    const struct comparison_run *run,
                                                    const struct wl_operation *operations,
                                                    size_t cut_step,
                                                    struct comparison_progress_oracle *oracle_out)
{
    struct ref_model *before = NULL;
    struct ref_model *after = NULL;
    uint8_t cut_key[WL_KEY_BYTES];
    enum comparison_status status = COMPARISON_STATUS_INVALID_ARGUMENT;

    if (session == NULL || config == NULL || run == NULL || run->steps == NULL ||
        operations == NULL || oracle_out == NULL || cut_step >= run->step_count ||
        run->steps[cut_step].operation_index >= config->operation_count) {
        return status;
    }
    status = comparison_create_tracked_model(config, &before);
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_create_tracked_model(config, &after);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_build_models(config, run, operations, cut_step, before, after);
    }
    if (status == COMPARISON_STATUS_OK &&
        wl_encode_key(operations[run->steps[cut_step].operation_index].key_id, cut_key) !=
            WL_STATUS_OK) {
        status = COMPARISON_STATUS_DEVICE_ERROR;
    }
    if (status == COMPARISON_STATUS_OK) {
        status =
            comparison_run_oracle(session, before, after, cut_key, sizeof(cut_key), oracle_out);
    }
    if (status == COMPARISON_STATUS_OK) {
        oracle_out->checked = true;
        oracle_out->keys_checked = (uint32_t)ref_model_known_key_count(before);
    }
    ref_model_destroy(before);
    ref_model_destroy(after);
    return status;
}
