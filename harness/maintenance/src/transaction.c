#include <oracle/oracle.h>

#include "executor.h"

static bool maintenance_transactions_supported(const struct kv_store *store)
{
    const struct kv_maintenance *maintenance = store->maintenance;

    return maintenance != NULL && maintenance->transaction_begin != NULL &&
           maintenance->transaction_put != NULL && maintenance->transaction_remove != NULL &&
           maintenance->transaction_commit != NULL && maintenance->transaction_abort != NULL;
}

enum maintenance_status maintenance_transaction_begin(struct maintenance_executor *executor)
{
    executor->transaction_open = true;
    executor->transaction_skipped = !maintenance_transactions_supported(&executor->store);
    if (executor->transaction_skipped) {
        ++executor->summary.skipped_count[WL_OPERATION_TRANSACTION_BEGIN];
        return MAINTENANCE_STATUS_OK;
    }
    if (executor->store.maintenance->transaction_begin(executor->store.context) != KV_STATUS_OK) {
        return MAINTENANCE_STATUS_IO_ERROR;
    }
    ref_model_destroy(executor->staged_model);
    executor->staged_model = NULL;
    if (ref_model_clone(executor->model, &executor->staged_model) != REF_STATUS_OK) {
        return MAINTENANCE_STATUS_NO_MEMORY;
    }
    ++executor->summary.executed_count[WL_OPERATION_TRANSACTION_BEGIN];
    return MAINTENANCE_STATUS_OK;
}

static enum maintenance_status maintenance_transaction_put(struct maintenance_executor *executor,
                                                           const struct wl_operation *operation)
{
    uint8_t key[WL_KEY_BYTES];
    uint8_t value[WL_VALUE_BYTES];

    if (wl_encode_key(operation->key_id, key) != WL_STATUS_OK ||
        wl_encode_value(operation->key_id, operation->generation, value) != WL_STATUS_OK) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    const enum kv_status status = executor->store.maintenance->transaction_put(
        executor->store.context, key, sizeof(key), value, sizeof(value));
    if (status == KV_STATUS_NO_SPACE) {
        ++executor->summary.refused_put_count;
    } else if (status != KV_STATUS_OK) {
        return MAINTENANCE_STATUS_IO_ERROR;
    } else if (maintenance_model_put(executor->staged_model, operation->key_id,
                                     operation->generation) != MAINTENANCE_STATUS_OK) {
        return MAINTENANCE_STATUS_NO_MEMORY;
    } else {
        executor->step_accepted = true;
    }
    ++executor->summary.executed_count[WL_OPERATION_PUT];
    return MAINTENANCE_STATUS_OK;
}

/* A delete inside a transaction sees the operations queued before it, so the model that it is
 * compared with is the staged one. */
static enum maintenance_status maintenance_transaction_remove(struct maintenance_executor *executor,
                                                              const struct wl_operation *operation)
{
    uint8_t key[WL_KEY_BYTES];

    if (wl_encode_key(operation->key_id, key) != WL_STATUS_OK) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    const enum kv_status status =
        executor->store.maintenance->transaction_remove(executor->store.context, key, sizeof(key));
    if (status != KV_STATUS_OK && status != KV_STATUS_NOT_FOUND) {
        return MAINTENANCE_STATUS_IO_ERROR;
    }
    ++executor->summary.executed_count[WL_OPERATION_DELETE];
    const bool held = maintenance_model_has(executor->staged_model, operation->key_id);
    if (held != (status == KV_STATUS_OK)) {
        maintenance_note_violation(
            executor,
            oracle_rule_name(held ? ORACLE_RULE_CONFIRMED_WRITE_MISSING : ORACLE_RULE_GHOST_VALUE),
            "a transaction delete contradicts the model");
        return MAINTENANCE_STATUS_OK;
    }
    if (held && maintenance_model_delete(executor->staged_model, operation->key_id) !=
                    MAINTENANCE_STATUS_OK) {
        return MAINTENANCE_STATUS_INVALID_ARGUMENT;
    }
    executor->step_accepted = held;
    return MAINTENANCE_STATUS_OK;
}

enum maintenance_status maintenance_transaction_operation(struct maintenance_executor *executor,
                                                          const struct wl_operation *operation)
{
    if (executor->transaction_skipped) {
        ++executor->summary.skipped_count[operation->kind];
        return MAINTENANCE_STATUS_OK;
    }
    return operation->kind == WL_OPERATION_PUT
               ? maintenance_transaction_put(executor, operation)
               : maintenance_transaction_remove(executor, operation);
}

/* Discards the staged operations and checks that the store still holds the committed model. */
static enum maintenance_status maintenance_abort_and_check(struct maintenance_executor *executor)
{
    if (executor->store.maintenance->transaction_abort(executor->store.context) != KV_STATUS_OK) {
        return MAINTENANCE_STATUS_IO_ERROR;
    }
    ref_model_destroy(executor->staged_model);
    executor->staged_model = NULL;
    return maintenance_check_state(executor, executor->model,
                                   MAINTENANCE_RULE_ABORTED_TRANSACTION_VISIBLE,
                                   "the store differs from the model after an abort");
}

/* A commit that the library accepts makes the staged model the committed one. A commit that it
 * refuses for lack of space leaves the transaction open, so the run aborts it. */
static enum maintenance_status maintenance_commit(struct maintenance_executor *executor)
{
    const enum kv_status status =
        executor->store.maintenance->transaction_commit(executor->store.context);

    ++executor->summary.executed_count[WL_OPERATION_TRANSACTION_COMMIT];
    if (status == KV_STATUS_OK) {
        executor->step_accepted = true;
        ref_model_destroy(executor->model);
        executor->model = executor->staged_model;
        executor->staged_model = NULL;
        return maintenance_check_state(executor, executor->model, NULL,
                                       "the state after a commit differs from the model");
    }
    if (status != KV_STATUS_NO_SPACE) {
        return MAINTENANCE_STATUS_IO_ERROR;
    }
    ++executor->summary.refused_commit_count;
    return maintenance_abort_and_check(executor);
}

enum maintenance_status maintenance_transaction_end(struct maintenance_executor *executor,
                                                    bool commit)
{
    executor->transaction_open = false;
    if (executor->transaction_skipped) {
        ++executor->summary.skipped_count[commit ? WL_OPERATION_TRANSACTION_COMMIT
                                                 : WL_OPERATION_TRANSACTION_ABORT];
        return MAINTENANCE_STATUS_OK;
    }
    if (commit) {
        return maintenance_commit(executor);
    }
    ++executor->summary.executed_count[WL_OPERATION_TRANSACTION_ABORT];
    return maintenance_abort_and_check(executor);
}
